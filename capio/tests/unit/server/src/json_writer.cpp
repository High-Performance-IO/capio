#include <gtest/gtest.h>

#include "utils/json_writer.hpp"

TEST(JsonWriterTest, WritesNestedValuesWithCommasAndEscapes) {
    JsonWriter json;
    json.beginObject()
        .key("s")
        .value("a\"b\\c\n\x01")
        .key("n")
        .value(-3)
        .key("b")
        .value(true)
        .key("d")
        .value(1.5)
        .key("inf")
        .value(1.0 / 0.0)
        .key("a")
        .beginArray()
        .value(1UL)
        .null()
        .raw("{\"x\":1}")
        .endArray()
        .key("e")
        .beginObject()
        .endObject()
        .endObject();
    EXPECT_EQ(json.str(), "{\"s\":\"a\\\"b\\\\c\\n\\u0001\",\"n\":-3,\"b\":true,\"d\":1.5,"
                          "\"inf\":null,\"a\":[1,null,{\"x\":1}],\"e\":{}}");
}
