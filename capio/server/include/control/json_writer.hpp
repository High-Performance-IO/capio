#ifndef CAPIO_SERVER_CONTROL_JSON_WRITER_HPP
#define CAPIO_SERVER_CONTROL_JSON_WRITER_HPP

#include <string>
#include <string_view>
#include <vector>

/**
 * @brief Writes the JSON of the replies of the control service, in one pass and without a
 * document in memory: the replies are only written, never read, by the server.
 *
 * Objects and arrays are opened and closed in order, and the writer puts the commas. Inside an
 * object every value follows a key():
 * @code
 * JsonWriter json;
 * json.beginObject().key("ok").value(true).key("files").beginArray().value("/a").endArray()
 *     .endObject();
 * json.str(); // {"ok":true,"files":["/a"]}
 * @endcode
 */
class JsonWriter {
    std::string _text; ///< the JSON written so far
    /// For each object or array open, whether a value was written in it (a comma comes next)
    std::vector<bool> _not_empty;
    bool _after_key = false; ///< whether the last thing written is a key

    /// @brief Write the comma before a value or a key, if one is due
    void _separate();

    /// @brief Write @p text as a JSON string, escaped
    /// @param text the text
    void _string(std::string_view text);

  public:
    /// @brief Open an object @return this writer
    JsonWriter &beginObject();
    /// @brief Close the object open last @return this writer
    JsonWriter &endObject();
    /// @brief Open an array @return this writer
    JsonWriter &beginArray();
    /// @brief Close the array open last @return this writer
    JsonWriter &endArray();

    /// @brief Write the key of the next value of an object
    /// @param name the key
    /// @return this writer
    JsonWriter &key(std::string_view name);

    /// @brief Write a string @param text the string @return this writer
    JsonWriter &value(std::string_view text);
    /// @brief Write a string @param text the string @return this writer
    JsonWriter &value(const char *text);
    /// @brief Write a boolean @param flag the boolean @return this writer
    JsonWriter &value(bool flag);
    /// @brief Write an integer @param number the integer @return this writer
    JsonWriter &value(long long number);
    /// @brief Write an integer @param number the integer @return this writer
    JsonWriter &value(int number) { return value(static_cast<long long>(number)); }
    /// @brief Write an integer @param number the integer @return this writer
    JsonWriter &value(long number) { return value(static_cast<long long>(number)); }
    /// @brief Write an integer @param number the integer @return this writer
    JsonWriter &value(unsigned long number);
    /// @brief Write an integer @param number the integer @return this writer
    JsonWriter &value(unsigned long long number);
    /// @brief Write an integer @param number the integer @return this writer
    JsonWriter &value(unsigned int number) { return value(static_cast<unsigned long>(number)); }
    /// @brief Write a number @param number the number @return this writer
    JsonWriter &value(double number);
    /// @brief Write null @return this writer
    JsonWriter &null();

    /**
     * @brief Write JSON that is already written, as a value
     * @param json a JSON value, written by another writer or received from another server
     * @return this writer
     */
    JsonWriter &raw(std::string_view json);

    /// @return the JSON written
    [[nodiscard]] const std::string &str() const { return _text; }
};

#endif // CAPIO_SERVER_CONTROL_JSON_WRITER_HPP
