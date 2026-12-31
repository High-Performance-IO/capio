/**
 * @file wire_frame.hpp
 * @brief Shared serialization and structural decoding for CAPIO server wire frames.
 */
#ifndef CAPIO_SERVER_REMOTE_WIRE_FRAME_HPP
#define CAPIO_SERVER_REMOTE_WIRE_FRAME_HPP

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "common/constants.hpp"

/**
 * @brief Owns the bytes and payload offsets of one CAPIO server wire frame.
 *
 * Wire frame layout:
 * ```text
 * +----------+---------------------+------------------+-----------------+----------------+
 * | type     | request size (BE)   | file size (BE)   | request bytes   | file bytes     |
 * +----------+---------------------+------------------+-----------------+----------------+
 * | 1 byte   | 8 bytes             | 8 bytes          | request size    | file size      |
 * +----------+---------------------+------------------+-----------------+----------------+
 * \_________________ 17-byte header _________________/   optional when file size is zero
 * ```
 *
 * The wire header is one type byte followed by two unsigned 64-bit big-endian sizes. The request
 * bytes follow the header, and the optional file bytes follow the request. This class performs no
 * socket I/O and does not decide which peer or connection owns a frame. The backends use it to
 * keep their framing independent from connection registration and request routing.
 *
 * Decoding checks the structural sizes and the common file-size limit. Protocol-specific rules,
 * such as which frame types a backend accepts and the maximum hello size, remain with the backend.
 */
class WireFrame {
  public:
    /// @brief Wire frame types shared by the MTCL and tailnet backends.
    enum class Type : unsigned char {
        request           = 1, ///< Textual request without a file payload.
        request_with_file = 2, ///< Textual request followed by a file payload.
        hello             = 3, ///< Tailnet peer hello carrying a node and workflow name.
        heartbeat         = 4, ///< Tailnet keepalive with two zero sizes.
    };

    /// @brief The fixed fields at the beginning of every wire frame.
    struct Header {
        unsigned char type         = 0; ///< Raw wire type byte.
        std::uint64_t request_size = 0; ///< Number of request bytes after the header.
        std::uint64_t file_size    = 0; ///< Number of file bytes after the request.
    };

    /// @brief Size in bytes of the fixed wire header.
    static constexpr size_t header_size                   = 17;
    /// @brief Maximum file payload accepted in one frame by the dynamic backends.
    static constexpr std::uint64_t max_file_transfer_size = 4ULL * 1024 * 1024 * 1024;
    /// @brief Maximum total size of a regular request frame accepted by MTCL.
    static constexpr size_t max_frame_size =
        header_size + CAPIO_SERVER_REQUEST_MAX_SIZE + static_cast<size_t>(max_file_transfer_size);

  private:
    std::vector<unsigned char> _bytes; ///< Complete frame, including its header and payloads.
    Header _header;                    ///< Decoded fixed fields of `_bytes`.

    /**
     * @brief Take ownership of an already structurally validated frame.
     * @param bytes Complete serialized frame.
     * @param header Fixed fields decoded from `bytes`.
     */
    WireFrame(std::vector<unsigned char> bytes, Header header)
        : _bytes(std::move(bytes)), _header(header) {}

    /**
     * @brief Write an unsigned 64-bit integer in big-endian order.
     * @param destination Output buffer with at least eight writable bytes.
     * @param value Value to serialize.
     */
    static void write_u64(unsigned char *destination, std::uint64_t value);

    /**
     * @brief Read an unsigned 64-bit big-endian integer.
     * @param source Input buffer with at least eight readable bytes.
     * @return Decoded integer value.
     */
    static std::uint64_t read_u64(const unsigned char *source);

  public:
    /**
     * @brief Read the fixed header without taking ownership of the frame bytes.
     * @param data Buffer containing at least `header_size` bytes, or `nullptr`.
     * @param size Number of readable bytes in `data`.
     * @return The decoded header, or `std::nullopt` when the buffer is too short or null.
     */
    [[nodiscard]] static std::optional<Header> read_header(const unsigned char *data, size_t size);

    /**
     * @brief Validate a complete frame without taking ownership of its bytes.
     * @param bytes Complete serialized frame, including its fixed header.
     * @return The decoded fixed fields, or `std::nullopt` when the header is incomplete or the
     * declared request and file sizes do not match the available bytes. The common file-size limit
     * is also checked; protocol-specific type and request-size rules are left to the caller.
     */
    [[nodiscard]] static std::optional<Header> validate(const std::vector<unsigned char> &bytes);

    /**
     * @brief Serialize a frame from separate request and file buffers.
     * @param type Wire frame type.
     * @param request Request bytes, which may be `nullptr` only when `request_size` is zero.
     * @param request_size Number of request bytes to copy.
     * @param file File bytes, which may be `nullptr` only when `file_size` is zero.
     * @param file_size Number of file bytes to copy.
     * @return Complete serialized frame.
     * @throws std::invalid_argument If a non-empty buffer is null, a size cannot be represented, or
     * the file exceeds `max_file_transfer_size`.
     */
    [[nodiscard]] static std::vector<unsigned char>
    encode(Type type, const char *request, size_t request_size, const char *file, size_t file_size);

    /**
     * @brief Decode and take ownership of one complete frame.
     * @param bytes Complete serialized frame, including its fixed header.
     * @return The decoded frame, or `std::nullopt` when the header is incomplete or the declared
     * request and file sizes do not match the available bytes. The common file-size limit is also
     * checked; protocol-specific type and request-size rules are left to the caller.
     */
    [[nodiscard]] static std::optional<WireFrame> decode(std::vector<unsigned char> bytes);

    /**
     * @brief Return the raw wire type byte.
     * @return The frame type as stored on the wire.
     */
    [[nodiscard]] unsigned char type() const { return _header.type; }

    /**
     * @brief Return the fixed fields of this frame.
     * @return The decoded header.
     */
    [[nodiscard]] const Header &header() const { return _header; }

    /**
     * @brief Copy the request bytes out of the owned frame.
     * @return Request bytes without the fixed header or file payload.
     */
    [[nodiscard]] std::string request() const;

    /**
     * @brief Locate the file payload owned by this frame.
     * @return Pointer to the first file byte, or to the end of the frame when the file is empty.
     */
    [[nodiscard]] const unsigned char *file_data() const;

    /**
     * @brief Return the number of file bytes owned by this frame.
     * @return File payload size in bytes.
     */
    [[nodiscard]] size_t file_size() const { return static_cast<size_t>(_header.file_size); }
};

#endif // CAPIO_SERVER_REMOTE_WIRE_FRAME_HPP
