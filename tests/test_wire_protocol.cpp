#include "core/commander_engine.hpp"
#include "wire/packets.hpp"

#include <cassert>
#include <cstdio>
#include <string_view>

using namespace core;
using namespace wire;

static void test_packet_sizes_and_golden_endian() {
    static_assert(kStateSyncPacketSize <= kMaxWirePacketSize);
    static_assert(kBeaconPacketSize <= kMaxWirePacketSize);
    static_assert(kHelloPacketSize <= kMaxWirePacketSize);
    static_assert(kSeatProfilePacketSize <= kMaxWirePacketSize);

    CommanderEngine e;
    e.init(0x11223344U, 2, 0x04D2U, true, 5000);
    e.set_table_config(6, 40, 5010);
    e.adjust_life(2, -13, 5020);
    e.adjust_cmdr_damage(0, 2, false, 9, 5030);
    e.adjust_cmdr_damage(0, 2, true, 4, 5040);
    e.adjust_counter(3, FieldKind::Poison, 7, 5050);
    e.adjust_counter(3, FieldKind::TaxPrimary, 3, 5060);
    e.adjust_counter(3, FieldKind::Energy, 12, 5070);
    e.adjust_counter(3, FieldKind::Rad, 5, 5080);
    e.adjust_counter(3, FieldKind::Experience, 9, 5090);
    e.toggle_monarch(4, 5100);
    e.toggle_initiative(5, 5110);
    e.set_local_focus(2, FieldKind::Life);

    uint8_t buf[kMaxWirePacketSize]{};
    const size_t n = encode_state_sync(e.export_snapshot(8100), buf);
    assert(n == kStateSyncPacketSize);
    assert(n <= 250);

    // Verify explicit little-endian magic 0x4344 -> [0x44, 0x43] and pod_id 0x04D2 -> [0xD2, 0x04]
    assert(buf[0] == 0x44);
    assert(buf[1] == 0x43);
    assert(buf[4] == 0xD2);
    assert(buf[5] == 0x04);

    PacketType pt{};
    uint16_t pod{};
    assert(peek_packet_type({buf, n}, pt, pod));
    assert(pt == PacketType::StateSync);
    assert(pod == 0x04D2U);

    StateSnapshot dec{};
    assert(decode_state_sync({buf, n}, dec));
    assert(dec.pod_id == 0x04D2U);
    assert(dec.sender_node_id == 0x11223344U);
    assert(dec.focus_seat == 2);
    assert(dec.focus_field == FieldKind::Life);
    assert(dec.life[2].value == 27);
    assert(dec.cmd_dmg[0][2].primary == 9);
    assert(dec.cmd_dmg[0][2].partner == 4);
    assert(dec.counters[3].poison == 7);
    assert(dec.counters[3].tax_primary_steps == 3);
    assert(dec.counters[3].energy == 12);
    assert(dec.counters[3].rad == 5);
    assert(dec.counters[3].experience == 9);
    assert(dec.monarch.seat == 4);
    assert(dec.initiative.seat == 5);
    assert(dec.live_turn_elapsed_sec == 3);

    // Single-bit corruption rejection anywhere in frame
    for (size_t i = 0; i < n; ++i) {
        buf[i] ^= 0x01U;
        StateSnapshot bad{};
        assert(!decode_state_sync({buf, n}, bad));
        buf[i] ^= 0x01U;
    }

    // Truncated & oversized rejection
    StateSnapshot bad{};
    assert(!decode_state_sync({buf, n - 1}, bad));
    uint8_t big[251]{};
    assert(!decode_state_sync({big, 251}, bad));
}

static void test_beacon_and_hello_roundtrip() {
    CommanderEngine host;
    host.init(0xAABBCCDD, 0, 9999, true, 1000);
    CommanderEngine peer;
    peer.init(0x12345678, 3, 9999, false, 1000);

    uint8_t hbuf[kMaxWirePacketSize]{};
    const size_t hlen = encode_hello(peer.export_hello(0x03), hbuf);
    assert(hlen == kHelloPacketSize);
    HelloInfo hdec{};
    assert(decode_hello({hbuf, hlen}, hdec));
    assert(hdec.pod_id == 9999);
    assert(hdec.node_id == 0x12345678);
    assert(hdec.preferred_seat == 3);
    assert(hdec.capabilities_flags == 0x03);
    assert(host.apply_remote_hello(hdec, 1050));

    BeaconInfo binfo = host.export_beacon(11, 4500);
    for (uint8_t i = 0; i < kMaxSeats; ++i) {
        binfo.seat_profile_rev[i] = static_cast<uint8_t>(10U + i);
    }
    uint8_t bbuf[kMaxWirePacketSize]{};
    const size_t blen = encode_beacon(binfo, bbuf);
    assert(blen == kBeaconPacketSize);
    BeaconInfo bdec{};
    assert(decode_beacon({bbuf, blen}, bdec));
    assert(bdec.pod_id == 9999);
    assert(bdec.wifi_channel == 11);
    assert(bdec.slot_leases[0] == 0xAABBCCDD);
    assert(bdec.slot_leases[1] == 0x12345678);
    assert(bdec.live_turn_elapsed_sec == 3);
    for (uint8_t i = 0; i < kMaxSeats; ++i) {
        assert(bdec.seat_profile_rev[i] == static_cast<uint8_t>(10U + i));
    }

    // Corrupt beacon CRC
    bbuf[10] ^= 0x80U;
    assert(!decode_beacon({bbuf, blen}, bdec));
}

static void test_expanded_counters_and_table_bit_isolation() {
    auto roundtrip = [](const StateSnapshot& src) {
        uint8_t buf[kMaxWirePacketSize]{};
        const size_t n = encode_state_sync(src, buf);
        assert(n == kStateSyncPacketSize);
        StateSnapshot dst{};
        assert(decode_state_sync({buf, n}, dst));
        return dst;
    };

    // FocusField 0..17 bit-4 preservation
    for (uint8_t fk = 0; fk <= static_cast<uint8_t>(FieldKind::DayNight); ++fk) {
        StateSnapshot s{};
        s.pod_id = 0x1111;
        s.game_epoch = 1;
        s.sender_node_id = 0x42;
        s.focus_seat = 3;
        s.focus_field = static_cast<FieldKind>(fk);
        const StateSnapshot d = roundtrip(s);
        assert(static_cast<uint8_t>(d.focus_field) == fk);
        assert(d.focus_seat == 3);
    }

    // Single-field max isolation for all CounterRegister fields on seat 4
    enum CtrField { TAX_P, TAX_PRT, PSN, AUTO_L, PRT, BLES, NRG, RAD, EXP, RING, SPD, IS_KO, NUM_FIELDS };
    for (int f = 0; f < NUM_FIELDS; ++f) {
        StateSnapshot s{};
        s.pod_id = 0x2222;
        s.game_epoch = 1;
        s.sender_node_id = 0x99;
        for (uint8_t i = 0; i < kMaxSeats; ++i) {
            s.counters[i].auto_cmdr_life_sub = false;
        }
        auto& c = s.counters[4];
        if (f == TAX_P) c.tax_primary_steps = 15;
        if (f == TAX_PRT) c.tax_partner_steps = 15;
        if (f == PSN) c.poison = 31;
        if (f == AUTO_L) c.auto_cmdr_life_sub = true;
        if (f == PRT) c.has_partner = true;
        if (f == BLES) c.citys_blessing = true;
        if (f == NRG) c.energy = 127;
        if (f == RAD) c.rad = 31;
        if (f == EXP) c.experience = 63;
        if (f == RING) c.ring_tier = 4;
        if (f == SPD) c.speed = 4;
        if (f == IS_KO) c.is_ko = true;
        c.stamp = pack_stamp(123, 5);

        const StateSnapshot d = roundtrip(s);
        const auto& dc = d.counters[4];
        assert(dc.tax_primary_steps == (f == TAX_P ? 15 : 0));
        assert(dc.tax_partner_steps == (f == TAX_PRT ? 15 : 0));
        assert(dc.poison == (f == PSN ? 31 : 0));
        assert(dc.auto_cmdr_life_sub == (f == AUTO_L));
        assert(dc.has_partner == (f == PRT));
        assert(dc.citys_blessing == (f == BLES));
        assert(dc.energy == (f == NRG ? 127 : 0));
        assert(dc.rad == (f == RAD ? 31 : 0));
        assert(dc.experience == (f == EXP ? 63 : 0));
        assert(dc.ring_tier == (f == RING ? 4 : 0));
        assert(dc.speed == (f == SPD ? 4 : 0));
        assert(dc.is_ko == (f == IS_KO));
        assert(dc.stamp == c.stamp);
    }

    // Table environment & RNG & starting_life presets roundtrip
    static constexpr int16_t kLifePresets[4] = {20, 25, 30, 40};
    for (int16_t sl : kLifePresets) {
        StateSnapshot s{};
        s.pod_id = 0x3333;
        s.game_epoch = 2;
        s.sender_node_id = 0x77;
        s.table_cfg = {5, sl, pack_stamp(9, 1)};
        s.storm = {63, pack_stamp(11, 2)};
        s.day_night = {DayNight::Night, pack_stamp(12, 3)};
        s.rng = {4, RngKind::D20, 20, pack_stamp(13, 4)};
        s.turn = {3, true, 29, 145, pack_stamp(14, 0)};
        const StateSnapshot d = roundtrip(s);
        assert(d.table_cfg.seat_count == 5);
        assert(d.table_cfg.starting_life == sl);
        assert(d.storm.count == 63);
        assert(d.day_night.state == DayNight::Night);
        assert(d.rng.actor_seat == 4);
        assert(d.rng.kind == RngKind::D20);
        assert(d.rng.result == 20);
        assert(d.turn.active_seat == 3);
        assert(d.turn.is_paused == true);
        assert(d.turn.picker_nonce == 29);
    }
}

static void test_seat_profile_and_owner_blob_roundtrip() {
    SeatProfileWireMsg src{};
    src.pod_id = 0x10BB;
    src.game_epoch = 3;
    src.sender_node_id = 0xCAFEBABEU;
    src.writer_slot = 2;
    src.sender_is_host = true;
    src.seat_index = 4;
    src.profile.owner_node_id = 0xCAFEBABEU;
    src.profile.profile_rev = 7;
    src.profile.is_ephemeral_guest = false;
    src.profile.partner_enabled = true;
    src.profile.auto_cmdr_life = false;
    src.profile.preferred_color_id = 4;
    src.profile.mana_mask = kManaU | kManaB | kManaG;
    src.profile.default_counter_focus = FieldKind::Experience;
    sanitize_ascii_field("Emmanuel", src.profile.nickname, 12, false);
    sanitize_ascii_field("EMMA", src.profile.arc_tag, 4, true);
    sanitize_ascii_field("Tasigur", src.profile.deck_name, 16, false);

    uint8_t pbuf[kMaxWirePacketSize]{};
    const size_t plen = encode_seat_profile(src, pbuf);
    assert(plen == kSeatProfilePacketSize);
    assert(plen == 58);

    PacketType pt{};
    uint16_t pod{};
    assert(peek_packet_type({pbuf, plen}, pt, pod));
    assert(pt == PacketType::SeatProfile);
    assert(pod == 0x10BB);

    SeatProfileWireMsg dst{};
    assert(decode_seat_profile({pbuf, plen}, dst));
    assert(dst.pod_id == src.pod_id);
    assert(dst.game_epoch == src.game_epoch);
    assert(dst.sender_node_id == src.sender_node_id);
    assert(dst.writer_slot == src.writer_slot);
    assert(dst.sender_is_host == src.sender_is_host);
    assert(dst.seat_index == src.seat_index);
    assert(dst.profile.owner_node_id == src.profile.owner_node_id);
    assert(dst.profile.profile_rev == 7);
    assert(!dst.profile.is_ephemeral_guest);
    assert(dst.profile.partner_enabled);
    assert(!dst.profile.auto_cmdr_life);
    assert(dst.profile.preferred_color_id == 4);
    assert(dst.profile.mana_mask == (kManaU | kManaB | kManaG));
    assert(dst.profile.default_counter_focus == FieldKind::Experience);
    assert(std::string_view(dst.profile.nickname) == "Emmanuel");
    assert(std::string_view(dst.profile.arc_tag) == "EMMA");
    assert(std::string_view(dst.profile.deck_name) == "Tasigur");

    for (size_t i = 0; i < plen; ++i) {
        pbuf[i] ^= 0x01U;
        SeatProfileWireMsg bad{};
        assert(!decode_seat_profile({pbuf, plen}, bad));
        pbuf[i] ^= 0x01U;
    }

    // 184B DeviceOwnerConfig NVS blob round-trip + CRC check
    DeviceOwnerConfig osrc{};
    sanitize_ascii_field("Saorla", osrc.nickname, 12, false);
    sanitize_ascii_field("SAOR", osrc.arc_tag, 4, true);
    osrc.preferred_color_id = 6;
    osrc.profile_rev = 12;
    osrc.theme.style = ThemeStyle::ManaRadialGlow;
    osrc.theme.ambient_turn_pulse = true;
    osrc.decks[0].used = true;
    sanitize_ascii_field("Tasigur", osrc.decks[0].deck_name, 16, false);
    osrc.decks[0].mana_mask = kManaU | kManaB | kManaG;
    osrc.decks[0].partner_enabled = false;
    osrc.decks[0].auto_cmdr_life = true;
    osrc.decks[0].default_counter_focus = FieldKind::Poison;
    osrc.decks[1].used = true;
    sanitize_ascii_field("TymnaKraum", osrc.decks[1].deck_name, 16, false);
    osrc.decks[1].mana_mask = kManaW | kManaU | kManaB | kManaR;
    osrc.decks[1].partner_enabled = true;
    osrc.decks[1].auto_cmdr_life = false;
    osrc.decks[1].default_counter_focus = FieldKind::Experience;
    osrc.active_deck_slot = 1;
    osrc.hw.rotation = ScreenRotation::Rot180;
    osrc.hw.dim = {90, 10, 30};
    osrc.hw.haptic_level = HapticLevel::LightTick;
    osrc.hw.turn_alert_haptic = false;
    osrc.hw.rotary = {true, true};

    uint8_t obuf[kOwnerConfigBlobSize]{};
    const size_t olen = encode_owner_config_blob(osrc, obuf);
    assert(olen == kOwnerConfigBlobSize);
    assert(olen == 184);

    DeviceOwnerConfig odst{};
    assert(decode_owner_config_blob({obuf, olen}, odst));
    assert(std::string_view(odst.nickname) == "Saorla");
    assert(std::string_view(odst.arc_tag) == "SAOR");
    assert(odst.preferred_color_id == 6);
    assert(odst.profile_rev == 12);
    assert(odst.theme.style == ThemeStyle::ManaRadialGlow);
    assert(odst.theme.ambient_turn_pulse);
    assert(odst.active_deck_slot == 1);
    assert(odst.decks[0].used && std::string_view(odst.decks[0].deck_name) == "Tasigur");
    assert(odst.decks[1].used && std::string_view(odst.decks[1].deck_name) == "TymnaKraum");
    assert(odst.decks[1].partner_enabled && !odst.decks[1].auto_cmdr_life);
    assert(odst.decks[1].default_counter_focus == FieldKind::Experience);
    assert(odst.hw.rotation == ScreenRotation::Rot180);
    assert(odst.hw.dim.active_brightness_pct == 90);
    assert(odst.hw.dim.dim_brightness_pct == 10);
    assert(odst.hw.dim.dim_timeout_sec == 30);
    assert(odst.hw.haptic_level == HapticLevel::LightTick);
    assert(!odst.hw.turn_alert_haptic);
    assert(odst.hw.rotary.invert_direction && odst.hw.rotary.fast_spin_accel);

    for (size_t i = 0; i < olen; ++i) {
        obuf[i] ^= 0x01U;
        DeviceOwnerConfig obad{};
        assert(!decode_owner_config_blob({obuf, olen}, obad));
        obuf[i] ^= 0x01U;
    }
}

int main() {
    test_packet_sizes_and_golden_endian();
    test_beacon_and_hello_roundtrip();
    test_expanded_counters_and_table_bit_isolation();
    test_seat_profile_and_owner_blob_roundtrip();
    std::printf("test_wire_protocol: ALL PASSED\n");
    return 0;
}
