#include "utils/http_client.hpp"

#include <stdexcept>

#include <curl/curl.h>

namespace {
/// Called by libcurl with each piece of the body of the answer: @p out is the string to append to
size_t append_to_string(char *data, const size_t size, const size_t count, void *out) {
    static_cast<std::string *>(out)->append(data, size * count);
    return size * count;
}
} // namespace

std::string HttpClient::get(const std::string &url, const std::string &header,
                            const std::string &user_password, const bool use_proxy) {
    CURL *curl = curl_easy_init();
    if (curl == nullptr) {
        throw std::runtime_error("cannot initialize libcurl");
    }
    std::string body;
    curl_slist *headers = header.empty() ? nullptr : curl_slist_append(nullptr, header.c_str());

    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, append_to_string);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &body);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 10L);
    // No signals: libcurl would use them for its timeouts, and this runs in threads
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    if (!user_password.empty()) {
        curl_easy_setopt(curl, CURLOPT_USERPWD, user_password.c_str());
    }
    if (!use_proxy) {
        curl_easy_setopt(curl, CURLOPT_NOPROXY, "*");
    }
    const CURLcode result = curl_easy_perform(curl);
    long status           = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
    curl_slist_free_all(headers);
    curl_easy_cleanup(curl);

    // The messages never contain the secrets: libcurl does not echo them
    if (result != CURLE_OK) {
        throw std::runtime_error(curl_easy_strerror(result));
    }
    if (status != 200) {
        throw std::runtime_error("HTTP " + std::to_string(status));
    }
    return body;
}
