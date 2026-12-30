/**
 * @file remote/handlers.hpp
 * @brief Umbrella header including the file-operation server-to-server request handlers.
 *
 * Includes `copy_file_range.hpp`, `directory.hpp`, `location.hpp`, `read.hpp`, and `stat.hpp`.
 * Relayed control-service handlers (`remote/handlers/control.hpp`) are included separately by
 * `listener.hpp`.
 */
#ifndef CAPIO_SERVER_REMOTE_HANDLERS_HPP
#define CAPIO_SERVER_REMOTE_HANDLERS_HPP

#include "handlers/copy_file_range.hpp"
#include "handlers/directory.hpp"
#include "handlers/location.hpp"
#include "handlers/read.hpp"
#include "handlers/stat.hpp"

#endif // CAPIO_SERVER_REMOTE_HANDLERS_HPP
