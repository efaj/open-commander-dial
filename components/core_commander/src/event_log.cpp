#include "core/event_log.hpp"

namespace core {

void GameEventLog::clear(uint64_t now_ms) {
    entries_.fill(GameLogEntry{});
    pending_.fill(PendingDelta{});
    epoch_anchor_ms_ = now_ms;
    head_id_ = 0;
    next_id_ = 1;
}

void GameEventLog::append_entry(LogEventKind kind, uint8_t seat, uint8_t aux,
                                  int16_t old_val, int16_t new_val, uint64_t at_ms) {
    const uint32_t id = next_id_++;
    GameLogEntry e{};
    e.id = id;
    e.rel_sec = (at_ms > epoch_anchor_ms_) ? static_cast<uint32_t>((at_ms - epoch_anchor_ms_) / 1000ULL) : 0U;
    e.old_val = old_val;
    e.new_val = new_val;
    e.kind = kind;
    e.seat = seat;
    e.aux = aux;
    e.flags = 0;
    entries_[(id - 1U) & (kCapacity - 1U)] = e;
    head_id_ = id;
}

void GameEventLog::commit_pending_slot(size_t idx) {
    PendingDelta& p = pending_[idx];
    if (!p.active) {
        return;
    }
    if (p.cur_val != p.start_val) {
        append_entry(p.kind, p.seat, p.aux, p.start_val, p.cur_val, p.last_change_ms);
    }
    p = PendingDelta{};
}

void GameEventLog::record_coalesced(LogEventKind kind, uint8_t seat, uint8_t aux,
                                      int16_t old_val, int16_t new_val, uint64_t now_ms) {
    if (old_val == new_val) {
        return;
    }
    flush_settled(now_ms);

    size_t free_idx = kMaxPending;
    size_t oldest_idx = 0;
    for (size_t i = 0; i < kMaxPending; ++i) {
        PendingDelta& p = pending_[i];
        if (p.active && p.kind == kind && p.seat == seat && p.aux == aux) {
            p.cur_val = new_val;
            p.last_change_ms = now_ms;
            return;
        }
        if (!p.active && free_idx == kMaxPending) {
            free_idx = i;
        }
        if (p.active && (!pending_[oldest_idx].active || p.last_change_ms < pending_[oldest_idx].last_change_ms)) {
            oldest_idx = i;
        }
    }

    size_t target_idx = free_idx;
    if (target_idx == kMaxPending) {
        commit_pending_slot(oldest_idx);
        target_idx = oldest_idx;
    }

    PendingDelta& dst = pending_[target_idx];
    dst.active = true;
    dst.kind = kind;
    dst.seat = seat;
    dst.aux = aux;
    dst.start_val = old_val;
    dst.cur_val = new_val;
    dst.last_change_ms = now_ms;
}

void GameEventLog::flush_settled(uint64_t now_ms) {
    while (true) {
        size_t earliest_idx = kMaxPending;
        for (size_t i = 0; i < kMaxPending; ++i) {
            const PendingDelta& p = pending_[i];
            if (!p.active || (now_ms - p.last_change_ms) <= kDeltaPreviewMs) {
                continue;
            }
            if (earliest_idx == kMaxPending || p.last_change_ms < pending_[earliest_idx].last_change_ms) {
                earliest_idx = i;
            }
        }
        if (earliest_idx == kMaxPending) {
            break;
        }
        commit_pending_slot(earliest_idx);
    }
}

void GameEventLog::flush_all(uint64_t /*now_ms*/) {
    while (true) {
        size_t earliest_idx = kMaxPending;
        for (size_t i = 0; i < kMaxPending; ++i) {
            const PendingDelta& p = pending_[i];
            if (!p.active) {
                continue;
            }
            if (earliest_idx == kMaxPending || p.last_change_ms < pending_[earliest_idx].last_change_ms) {
                earliest_idx = i;
            }
        }
        if (earliest_idx == kMaxPending) {
            break;
        }
        commit_pending_slot(earliest_idx);
    }
}

void GameEventLog::record_discrete(LogEventKind kind, uint8_t seat, uint8_t aux,
                                     int16_t old_val, int16_t new_val, uint64_t now_ms) {
    flush_all(now_ms);
    append_entry(kind, seat, aux, old_val, new_val, now_ms);
}

bool GameEventLog::get_entry(uint32_t id, GameLogEntry& out) const {
    if (head_id_ == 0 || id < tail_id() || id > head_id_) {
        return false;
    }
    out = entries_[(id - 1U) & (kCapacity - 1U)];
    return out.id == id;
}

} // namespace core
