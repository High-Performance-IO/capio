/**
 * @file wire_frame.cpp
 * @brief Implementation of the shared CAPIO server wire-frame codec.
 */
#include "remote/wire_frame.hpp"

#include <cstring>
#include <limits>
#include <stdexcept>
#include <utility>

void WireFrame::write_u64(unsigned char *destination, const std::uint64_t value) {
    std::uint64_t remaining = value;
    for (int i = 7; i >= 0; --i) {
        destination[i] = static_cast<unsigned char>(remaining);
        remaining >>= 8;
    }
}

std::uint64_t WireFrame::read_u64(const unsigned char *source) {
    std::uint64_t value = 0;
    for (int i = 0; i < 8; ++i) {
        value = (value << 8) | source[i];
    }
    return value;
}

std::optional<WireFrame::Header> WireFrame::read_header(const unsigned char *const data,
                                                        const size_t size) {
    if (data == nullptr || size < header_size) {
        return std::nullopt;
    }
    return Header{data[0], read_u64(data + 1), read_u64(data + 9)};
}

std::vector<unsigned char> WireFrame::encode(const Type type, const char *const request,
                                             const size_t request_size, const char *const file,
                                             const size_t file_size) {
    if ((request_size != 0 && request == nullptr) || (file_size != 0 && file == nullptr) ||
        file_size > max_file_transfer_size ||
        request_size > std::numeric_limits<size_t>::max() - header_size ||
        file_size > std::numeric_limits<size_t>::max() - header_size - request_size) {
        throw std::invalid_argument("Invalid wire frame buffer or size");
    }

    std::vector<unsigned char> bytes(header_size + request_size + file_size);
    bytes[0] = static_cast<unsigned char>(type);
    write_u64(bytes.data() + 1, request_size);
    write_u64(bytes.data() + 9, file_size);
    if (request_size != 0) {
        std::memcpy(bytes.data() + header_size, request, request_size);
    }
    if (file_size != 0) {
        std::memcpy(bytes.data() + header_size + request_size, file, file_size);
    }
    return bytes;
}

std::optional<WireFrame::Header> WireFrame::validate(const std::vector<unsigned char> &bytes) {
    const auto header = read_header(bytes.data(), bytes.size());
    if (!header) {
        return std::nullopt;
    }

    const size_t payload_size = bytes.size() - header_size;
    if (header->request_size > payload_size || header->file_size > max_file_transfer_size ||
        header->file_size > std::numeric_limits<size_t>::max() ||
        header->file_size != payload_size - static_cast<size_t>(header->request_size)) {
        return std::nullopt;
    }
    return header;
}

std::optional<WireFrame> WireFrame::decode(std::vector<unsigned char> bytes) {
    const auto header = validate(bytes);
    if (!header) {
        return std::nullopt;
    }
    return WireFrame(std::move(bytes), *header);
}

std::string WireFrame::request() const {
    const auto begin = _bytes.begin() + static_cast<std::ptrdiff_t>(header_size);
    const auto end   = begin + static_cast<std::ptrdiff_t>(_header.request_size);
    return std::string(begin, end);
}

const unsigned char *WireFrame::file_data() const {
    return _bytes.data() + header_size + static_cast<size_t>(_header.request_size);
}
