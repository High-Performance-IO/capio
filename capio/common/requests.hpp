#ifndef CAPIO_COMMON_REQUESTS_HPP
#define CAPIO_COMMON_REQUESTS_HPP

constexpr const int CAPIO_REQUEST_ACCESS           = 0;
constexpr const int CAPIO_REQUEST_CLONE            = 1;
constexpr const int CAPIO_REQUEST_CLOSE            = 2;
constexpr const int CAPIO_REQUEST_CREATE           = 3;
constexpr const int CAPIO_REQUEST_CREATE_EXCLUSIVE = 4;
constexpr const int CAPIO_REQUEST_DUP              = 5;
constexpr const int CAPIO_REQUEST_EXIT_GROUP       = 6;
constexpr const int CAPIO_REQUEST_FSTAT            = 7;
constexpr const int CAPIO_REQUEST_GETDENTS         = 8;
constexpr const int CAPIO_REQUEST_GETDENTS64       = 9;
constexpr const int CAPIO_REQUEST_HANDSHAKE_NAMED  = 10;
constexpr const int CAPIO_REQUEST_MKDIR            = 11;
constexpr const int CAPIO_REQUEST_OPEN             = 12;
constexpr const int CAPIO_REQUEST_READ             = 13;
constexpr const int CAPIO_REQUEST_RENAME           = 14;
constexpr const int CAPIO_REQUEST_SEEK             = 15;
constexpr const int CAPIO_REQUEST_SEEK_DATA        = 16;
constexpr const int CAPIO_REQUEST_SEEK_END         = 17;
constexpr const int CAPIO_REQUEST_SEEK_HOLE        = 18;
constexpr const int CAPIO_REQUEST_STAT             = 19;
constexpr const int CAPIO_REQUEST_UNLINK           = 20;
constexpr const int CAPIO_REQUEST_WRITE            = 21;
constexpr const int CAPIO_REQUEST_RMDIR            = 22;
constexpr const int CAPIO_REQUEST_COPY_FILE_RANGE  = 23;
constexpr const int CAPIO_REQUEST_CONSENT          = 24;
constexpr const int CAPIO_REQUEST_READ_FS          = 25;
constexpr const int CAPIO_REQUEST_CREATE_FS        = 26;
constexpr const int CAPIO_REQUEST_OPEN_FS          = 27;
constexpr const int CAPIO_REQUEST_RENAME_FS        = 28;
constexpr const int CAPIO_REQUEST_PATH_PART        = 29;
constexpr const int CAPIO_REQUEST_SETATTR          = 30;

constexpr const int CAPIO_NR_REQUESTS = 31;

/* A MODE, USER OR GROUP OF A FILE THAT IS NOT GIVEN: chown(2) takes -1 to leave one as it is */
constexpr const unsigned int CAPIO_ATTRIBUTE_UNCHANGED = static_cast<unsigned int>(-1);

/* WHETHER A DESCRIPTOR OF CAPIO_REQUEST_CREATE_FS MAKES ITS CLIENT A PRODUCER */
constexpr const int CAPIO_FS_NOT_PRODUCED            = 0; ///< read-only, or inherited with fork
constexpr const int CAPIO_FS_PRODUCED                = 1; ///< created, or opened to write
constexpr const int CAPIO_FS_PRODUCED_IF_NO_PRODUCER = 2; ///< writable, inherited with exec

/* VARIANT OF THE CLIENT, IN THE HANDSHAKE */
constexpr const char CAPIO_VARIANT_MEMORY = 'M';
constexpr const char CAPIO_VARIANT_FS     = 'F';

/* WHAT A CLIENT IS, IN THE HANDSHAKE AFTER ITS VARIANT ("M:posix-memory"). A library that embeds
 * the client (libcapio, PyCAPIO) defines CAPIO_CLIENT_KIND to its own name when it builds it; any
 * name of letters, digits, '.', '_' and '-' is accepted, so that new clients need no new code. A
 * client that sends none (one of an older release) is reported by its variant only. */
constexpr char CAPIO_CLIENT_KIND_POSIX_MEMORY[] = "posix-memory"; ///< libcapio_posix.so
constexpr char CAPIO_CLIENT_KIND_POSIX_FS[]     = "posix-fs";     ///< libcapio_posix_fs.so
constexpr char CAPIO_CLIENT_KIND_LIBCAPIO[]     = "libcapio";     ///< the libcapio library
constexpr char CAPIO_CLIENT_KIND_PYCAPIO[]      = "pycapio";      ///< PyCAPIO, over libcapio
constexpr int CAPIO_CLIENT_KIND_MAX_LENGTH      = 63;             ///< the longest name of a kind

/* REPLY TO A CLIENT OF ANOTHER VARIANT THAN ITS WORKFLOW'S */
constexpr const long long CAPIO_REPLY_VARIANT_REFUSED = -0x7ff000000000CA10LL;
/* REPLY TO AN FS CLIENT WHOSE CAPIO_DIR IS NOT THE DIRECTORY ITS SERVER STREAMS THROUGH */
constexpr const long long CAPIO_REPLY_ROOT_REFUSED    = -0x7ff000000000CA11LL;

/* REPLY ABOUT A PATH EXCLUDED FROM CAPIO: THE CLIENT LEAVES THE CALL TO THE KERNEL */
constexpr const long long CAPIO_REPLY_EXCLUDED       = -0x7ff000000000CA12LL;
/// @brief Answer to a read or getdents of a descriptor that the server does not know
constexpr const long long CAPIO_REPLY_BAD_DESCRIPTOR = -0x7ff000000000CA13LL;
/// @brief Reply to a request that needed another server, when that server is not connected. The
/// call of the client fails with EIO.
constexpr const long long CAPIO_REPLY_SERVER_LOST    = -0x7ff000000000CA14LL;

/*REQUESTS FOR SERVER TO SERVER COMMUNICATION*/

constexpr const int CAPIO_SERVER_REQUEST_READ                   = 0;
constexpr const int CAPIO_SERVER_REQUEST_READ_REPLY             = 1;
constexpr const int CAPIO_SERVER_REQUEST_STAT                   = 2;
constexpr const int CAPIO_SERVER_REQUEST_STAT_REPLY             = 3;
constexpr const int CAPIO_SERVER_REQUEST_COPY_FILE_RANGE        = 4;
constexpr const int CAPIO_SERVER_REQUEST_COPY_FILE_RANGE_REPLY  = 5;
constexpr const int CAPIO_SERVER_REQUEST_LOCATION_ANNOUNCE      = 6;
constexpr const int CAPIO_SERVER_REQUEST_LOCATION_FORGET        = 7;
constexpr const int CAPIO_SERVER_REQUEST_LOCATION_QUERY         = 8;
constexpr const int CAPIO_SERVER_REQUEST_LOCATION_ANSWER        = 9;
constexpr const int CAPIO_SERVER_REQUEST_UNLINK                 = 10;
constexpr const int CAPIO_SERVER_REQUEST_UNLINK_REPLY           = 11;
constexpr const int CAPIO_SERVER_REQUEST_RENAME                 = 12;
constexpr const int CAPIO_SERVER_REQUEST_RENAME_REPLY           = 13;
constexpr const int CAPIO_SERVER_REQUEST_WRITE                  = 14;
constexpr const int CAPIO_SERVER_REQUEST_CLOSE                  = 15;
constexpr const int CAPIO_SERVER_REQUEST_CREATE                 = 16;
constexpr const int CAPIO_SERVER_REQUEST_SETATTR                = 17;
constexpr const int CAPIO_SERVER_REQUEST_DIRECTORY_ENTRY_ADD    = 18;
constexpr const int CAPIO_SERVER_REQUEST_DIRECTORY_ENTRY_REMOVE = 19;

constexpr const int CAPIO_SERVER_REQUEST_CONTROL       = 20;
constexpr const int CAPIO_SERVER_REQUEST_CONTROL_REPLY = 21;

constexpr const int CAPIO_SERVER_NR_REQUEST = 22;

#endif // CAPIO_COMMON_REQUESTS_HPP
