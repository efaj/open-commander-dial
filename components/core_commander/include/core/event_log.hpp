#pragma once

#include "core/commander_types.hpp"

#include <array>
#include <cstddef>
#include <cstdint>

namespace core {

enum class LogEventKind : uint8_t {
    None = 0,
    LifeChange = 1,
    CmdrDamage = 2,
    CounterChange = 3,
    MonarchChange = 4,
    InitiativeChange = 5,
    CitysBlessing = 6,
    DayNightChange = 7,
    TurnPass = 8,
    CoinFlip = 9,
    DiceRoll = 10,
    FirstPlayer = 11,
    GameReset = 12,
    PlayerEliminated = 13,
    PlayerRevived = 14
};

struct GameLogEntry {
    uint32_t id{0};
    uint32_t rel_sec{0};
    int16_t old_val{0};
    int16_t new_val{0};
    LogEventKind kind{LogEventKind::None};
    uint8_t seat{kNoSeat};
    uint8_t aux{0};
    uint8_t flags{0};
};

static_assert(sizeof(GameLogEntry) == 16, "GameLogEntry must be exactly 16 bytes");

class GameEventLog {
public:
    static constexpr size_t kCapacity = 256;
    static constexpr size_t kMaxPending = 24;

    void clear(uint64_t now_ms);

    void record_coalesced(LogEventKind kind, uint8_t seat, uint8_t aux,
                          int16_t old_val, int16_t new_val, uint64_t now_ms);
    void flush_settled(uint64_t now_ms);
    void flush_all(uint64_t now_ms);

    void record_discrete(LogEventKind kind, uint8_t seat, uint8_t aux,
                         int16_t old_val, int16_t new_val, uint64_t now_ms);

    uint32_t head_id() const { return head_id_; }
    uint32_t tail_id() const {
        if (head_id_ == 0) {
            return 0;
        }
        return (head_id_ > kCapacity) ? static_cast<uint32_t>(head_id_ - kCapacity + 1U) : 1U;
    }
    size_t size() const {
        if (head_id_ == 0) {
            return 0;
        }
        return static_cast<size_t>(head_id_ - tail_id() + 1U);
    }
    bool get_entry(uint32_t id, GameLogEntry& out) const;

private:
    struct PendingDelta {
        uint64_t last_change_ms{0};
        int16_t start_val{0};
        int16_t cur_val{0};
        LogEventKind kind{LogEventKind::None};
        uint8_t seat{kNoSeat};
        uint8_t aux{0};
        bool active{false};
    };

    void append_entry(LogEventKind kind, uint8_t seat, uint8_t aux,
                      int16_t old_val, int16_t new_val, uint64_t at_ms);
    void commit_pending_slot(size_t idx);

    std::array<GameLogEntry, kCapacity> entries_{};
    std::array<PendingDelta, kMaxPending> pending_{};
    uint64_t epoch_anchor_ms_{0};
    uint32_t head_id_{0};
    uint32_t next_id_{1};
};

} // namespace core
