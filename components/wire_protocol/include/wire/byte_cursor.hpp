#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

namespace wire {

class ByteWriter {
public:
    explicit ByteWriter(std::span<uint8_t> buf) : buf_(buf) {}

    bool write_u8(uint8_t v) {
        if (pos_ + 1 > buf_.size()) {
            ok_ = false;
            return false;
        }
        buf_[pos_++] = v;
        return true;
    }

    bool write_u16(uint16_t v) {
        if (pos_ + 2 > buf_.size()) {
            ok_ = false;
            return false;
        }
        buf_[pos_++] = static_cast<uint8_t>(v & 0xFFU);
        buf_[pos_++] = static_cast<uint8_t>((v >> 8) & 0xFFU);
        return true;
    }

    bool write_i16(int16_t v) {
        return write_u16(static_cast<uint16_t>(v));
    }

    bool write_u32(uint32_t v) {
        if (pos_ + 4 > buf_.size()) {
            ok_ = false;
            return false;
        }
        buf_[pos_++] = static_cast<uint8_t>(v & 0xFFU);
        buf_[pos_++] = static_cast<uint8_t>((v >> 8) & 0xFFU);
        buf_[pos_++] = static_cast<uint8_t>((v >> 16) & 0xFFU);
        buf_[pos_++] = static_cast<uint8_t>((v >> 24) & 0xFFU);
        return true;
    }

    size_t position() const { return pos_; }
    bool ok() const { return ok_; }

private:
    std::span<uint8_t> buf_;
    size_t pos_{0};
    bool ok_{true};
};

class ByteReader {
public:
    explicit ByteReader(std::span<const uint8_t> buf) : buf_(buf) {}

    uint8_t read_u8() {
        if (pos_ + 1 > buf_.size()) {
            ok_ = false;
            return 0;
        }
        return buf_[pos_++];
    }

    uint16_t read_u16() {
        if (pos_ + 2 > buf_.size()) {
            ok_ = false;
            return 0;
        }
        const uint16_t lo = buf_[pos_++];
        const uint16_t hi = buf_[pos_++];
        return static_cast<uint16_t>(lo | (hi << 8));
    }

    int16_t read_i16() {
        return static_cast<int16_t>(read_u16());
    }

    uint32_t read_u32() {
        if (pos_ + 4 > buf_.size()) {
            ok_ = false;
            return 0;
        }
        const uint32_t b0 = buf_[pos_++];
        const uint32_t b1 = buf_[pos_++];
        const uint32_t b2 = buf_[pos_++];
        const uint32_t b3 = buf_[pos_++];
        return b0 | (b1 << 8) | (b2 << 16) | (b3 << 24);
    }

    size_t position() const { return pos_; }
    size_t remaining() const { return (pos_ <= buf_.size()) ? (buf_.size() - pos_) : 0; }
    bool ok() const { return ok_; }

private:
    std::span<const uint8_t> buf_;
    size_t pos_{0};
    bool ok_{true};
};

} // namespace wire
