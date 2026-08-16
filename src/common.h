#pragma once

#include <bitset>
#include <bits/fs_fwd.h>
#include <fmt/core.h>
#include <fmt/chrono.h>
#include <fmt/color.h>
#include <uuid_v4.h>

#define RM_HANDLEABLE_SIGNALS SIGTERM, SIGINT

#define RM_LOG_AUTO_PREFIX __PRETTY_FUNCTION__

#define RM_LOG_LEVEL_PREFIX_TRACE " [TRACE] "
#define RM_LOG_LEVEL_PREFIX_DEBUG " [DEBUG] "
#define RM_LOG_LEVEL_PREFIX_INFO " [INFO]  "
#define RM_LOG_LEVEL_PREFIX_WARN fmt::format(fg(fmt::color::gold), " [WARN]  ")
#define RM_LOG_LEVEL_PREFIX_ERROR fmt::format(fg(fmt::color::indian_red), " [ERROR] ")
#define RM_LOG_LEVEL_PREFIX_FATAL fmt::format(fg(fmt::color::red), " [FATAL] ")

#define RM_LOG(__logLevelPrefix__, __prefix__, __message__)                                                             \
    do                                                                                                                  \
    {                                                                                                                   \
        fmt::print("[{}] {}[{}]: {}\n", std::chrono::system_clock::now(), __logLevelPrefix__, __prefix__, __message__); \
    } while (0)

#ifdef RM_DEBUG
#define RM_LOG_DEBUG(__logLevelPrefix__, __prefix__, __message__) RM_LOG(__logLevelPrefix__, __prefix__, __message__)
#else
#define RM_LOG_DEBUG(__logLevelPrefix__, __prefix__, __message__)
#endif

#define RM_DECLARE_SINGLETON(__className__, ...)                   \
private:                                                           \
    static std::unique_ptr<__className__> singletonInstance;       \
    static bool isInitialized;                                     \
                                                                   \
public:                                                            \
    __className__() {}                                             \
    int init(__VA_ARGS__);                                         \
    int destroy();                                                 \
                                                                   \
    __className__(const __className__ &) = delete;                 \
    __className__ &operator=(const __className__ &) = delete;      \
                                                                   \
    static __className__ *getInstance()                            \
    {                                                              \
        if (!singletonInstance)                                    \
        {                                                          \
            singletonInstance = std::make_unique<__className__>(); \
        }                                                          \
        return singletonInstance.get();                            \
    }                                                              \
                                                                   \
    static void releaseInstance()                                  \
    {                                                              \
        singletonInstance.reset();                                 \
    }

#define RM_HTTP_CODE_OK 200
#define RM_HTTP_CODE_BAD_REQUEST 400
#define RM_HTTP_CODE_UNAUTHORIZED 401
#define RM_HTTP_CODE_NOT_FOUND 404
#define RM_HTTP_CODE_TOO_MANY_REQUESTS 429
#define RM_HTTP_CODE_INTERNAL_ERROR 500
#define RM_HTTP_CODE_SERVICE_UNAVAILABLE 503

#define RM_ERROR_CODE_THRESHOLD 600

#define RM_ERROR_CODE_FILE_NOT_FOUND 700

#define RM_ERROR_CODE_ALREADY_INITIALIZED 800
#define RM_ERROR_CODE_NOT_INITIALIZED 801

#define RM_ERROR_CODE_LIB_STD 900
#define RM_ERROR_CODE_LIB_YAML 901
#define RM_ERROR_CODE_LIB_SQLITE 902
#define RM_ERROR_CODE_LIB_HTTP 903
#define RM_ERROR_CODE_LIB_JSON 904

#define RM_ERROR_CODE_UNKNOWN 1000

inline void printTable(const std::vector<std::vector<std::string> > &tableContents) {
    const uint32_t w = tableContents[0].size();
    const uint32_t h = tableContents.size();

    std::vector<uint32_t> maxContentLengths(w);

    for (uint32_t column = 0; column < w; column++) {
        uint32_t max = tableContents[0][column].size();
        for (uint32_t row = 1; row < h; row++) {
            if (tableContents[row][column].size() > max) {
                max = tableContents[row][column].size();
            }
        }
        maxContentLengths[column] = max;
    }

    std::string border;
    std::vector<std::string> rows(h);

    for (uint32_t column = 0; column < w; column++) {
        border += fmt::format(fmt::runtime("+-{:-<" + std::to_string(maxContentLengths[column]) + "}-"), "");
        rows[0] += fmt::format(fmt::runtime("| {:^" + std::to_string(maxContentLengths[column]) + "} "), tableContents[0][column]);
        for (uint32_t row = 1; row < h; row++) {
            rows[row] += fmt::format(fmt::runtime("| {:>" + std::to_string(maxContentLengths[column]) + "} "), tableContents[row][column]);
        }
    }
    border += '+';
    for (uint32_t row = 0; row < h; row++) {
        rows[row] += '|';
    }

    RM_LOG(RM_LOG_LEVEL_PREFIX_INFO, RM_LOG_AUTO_PREFIX, border);
    RM_LOG(RM_LOG_LEVEL_PREFIX_INFO, RM_LOG_AUTO_PREFIX, rows[0]);
    RM_LOG(RM_LOG_LEVEL_PREFIX_INFO, RM_LOG_AUTO_PREFIX, border);

    for (uint32_t row = 1; row < h; row++) {
        RM_LOG(RM_LOG_LEVEL_PREFIX_INFO, RM_LOG_AUTO_PREFIX, rows[row]);
    }

    RM_LOG(RM_LOG_LEVEL_PREFIX_INFO, RM_LOG_AUTO_PREFIX, border);
}

inline void replaceInString(std::string &string, const std::string &from, const std::string &to) {
    size_t startPos = 0;

    while ((startPos = string.find(from, startPos)) != std::string::npos) {
        string.replace(startPos, from.length(), to);
        startPos += to.length();
    }
}

inline std::vector<std::string> splitString(std::string string, const char token) {
    std::vector<std::string> result;

    size_t pos = string.find(token);
    size_t initialPos = 0;

    while (pos != std::string::npos) {
        result.push_back(string.substr(initialPos, pos - initialPos));
        initialPos = pos + 1;

        pos = string.find(token, initialPos);
    }

    result.push_back(string.substr(initialPos, std::min(pos, string.size()) - initialPos));

    return result;
}

inline void unpackUUID(const UUIDv4::UUID& uuid, int64_t &x, int64_t &y) {
    char bytes[16];
    uuid.bytes(bytes);
    memcpy(&x, bytes + 8, 8);
    memcpy(&y, bytes, 8);
}

inline bool checkStringForValidHex(std::string string, const uint32_t len = 0) {
    if (len != 0 and string.size() != len) {
        RM_LOG(RM_LOG_LEVEL_PREFIX_ERROR, RM_LOG_AUTO_PREFIX, fmt::format("Failed to parse string (\"{}\") as a HEX string: failed length test: must be {}, got {}", string, len, string.size()));
        return false;
    }

    constexpr int lookupTable[256] = {
        -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, // 0
        -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, // 1
        -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, // 2
        0, 1, 2, 3, 4, 5, 6, 7, 8, 9, -1, -1, -1, -1, -1, -1, // 3
        -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, // 4
        -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, // 5
        -1, 10, 11, 12, 13, 14, 15, -1, -1, -1, -1, -1, -1, -1, -1, -1, // 6
        -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, // 7
        -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, // 8
        -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, // 9
        -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, // a
        -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, // b
        -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, // c
        -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, // d
        -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, // e
        -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, // f
    };

    for (const char &character: string) {
        if (lookupTable[character] == -1) {
            RM_LOG(RM_LOG_LEVEL_PREFIX_ERROR, RM_LOG_AUTO_PREFIX, fmt::format("Failed to parse string (\"{}\") as a HEX string: invalid character '{}' for a HEX number", string, character));
            return false;
        }
    }
    return true;
}

inline bool checkStringForValidHexColor(std::string string) {
    if (string.empty() or string[0] != '#') {
        RM_LOG(RM_LOG_LEVEL_PREFIX_ERROR, RM_LOG_AUTO_PREFIX, fmt::format("Failed to parse string (\"{}\") as a HEX color. Note: expected format is \"#rrggbb\"", string));
        return false;
    }
    return checkStringForValidHex(string.substr(1), 6);
}

inline bool checkStringForValidUUID(std::string string) {
    if (string.empty() or string.size() != 36 or (string[8] != '-' or string[13] != '-' or string[18] != '-' or string[23] != '-')) {
        RM_LOG(RM_LOG_LEVEL_PREFIX_ERROR, RM_LOG_AUTO_PREFIX, fmt::format("Failed to parse string (\"{}\") as a UUID. Note: expected format is \"12345678-1234-1234-1234-123456789abc\"", string));
        return false;
    }

    return checkStringForValidHex(string.substr(0, 8)) and
           checkStringForValidHex(string.substr(9, 4)) and
           checkStringForValidHex(string.substr(14, 4)) and
           checkStringForValidHex(string.substr(19, 4)) and
           checkStringForValidHex(string.substr(24, 12));
}

template<class T>
inline bool hexStringToInt(std::string string, T &result, const uint32_t len = 0) {
    if (ceil(string.length() / 2.0f) > sizeof(T)) {
        RM_LOG(RM_LOG_LEVEL_PREFIX_ERROR, RM_LOG_AUTO_PREFIX, fmt::format("Failed to parse string (\"{}\") as a HEX: return type has not enough capacity for {} bytes of data (max {})", string, ceil(string.size() / 2.0f), sizeof(T)));
        return false;
    }

    if (not checkStringForValidHex(string, len)) {
        return false;
    }

    std::stringstream ss;
    ss << std::hex << string;
    ss >> result;

    return true;
}

template<class T>
inline bool intToHexString(T val, std::string &result, uint32_t len = 0) {
    if (len == 0) {
        len = sizeof(T) * 2;
    }
    if (len < 2 * sizeof(T)) {
        RM_LOG(RM_LOG_LEVEL_PREFIX_ERROR, RM_LOG_AUTO_PREFIX, fmt::format("Failed to convert int {} to a HEX string: required length is less than max possible value of given type (must be at least {})", val, sizeof(T) *2 ));
        return false;
    }

    std::stringstream stream;
    stream << std::setfill('0') << std::setw(len) << std::hex << val;
    result = std::string(stream.str());

    return true;
}

inline bool checkStringForValidBase64(std::string string, const uint32_t len = 0) {
    if (len != 0 and string.size() != len) {
        RM_LOG(RM_LOG_LEVEL_PREFIX_ERROR, RM_LOG_AUTO_PREFIX, fmt::format("Failed to parse string (\"{}\") as a Base64 string: failed length test: must be {}, got {}", string, len, string.size()));
        return false;
    }

    constexpr int lookupTable[256] = {
        -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, // 0
        -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, // 1
        -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, 62, -1, -1, -1, 63, // 2
        52, 53, 54, 55, 56, 57, 58, 59, 60, 61, -1, -1, -1, -1, -1, -1, // 3
        -1, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, // 4
        15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, -1, -1, -1, -1, -1, // 5
        -1, 26, 27, 28, 29, 30, 31, 32, 33, 34, 35, 36, 37, 38, 39, 40, // 6
        41, 42, 43, 44, 45, 46, 47, 48, 49, 50, 51, -1, -1, -1, -1, -1, // 7
        -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, // 8
        -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, // 9
        -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, // a
        -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, // b
        -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, // c
        -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, // d
        -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, // e
        -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, // f
    };

    for (size_t i = 0; i < string.size(); i++) {
        if (string[i] == '=') {
            if (not (i == string.size() - 1 or i == string.size() - 2)) {
                RM_LOG(RM_LOG_LEVEL_PREFIX_ERROR, RM_LOG_AUTO_PREFIX, fmt::format("Failed to parse string (\"{}\") as a Base64 string: padding character '=' is not at the end of input", string));
                return false;
            }
            continue;
        }
        if (lookupTable[string[i]] == -1) {
            RM_LOG(RM_LOG_LEVEL_PREFIX_ERROR, RM_LOG_AUTO_PREFIX, fmt::format("Failed to parse string (\"{}\") as a Base64 string: invalid character '{}' for a Base64 number", string, string[i]));
            return false;
        }
    }
    return true;
}

inline bool base64StringToAsciiString(const std::string &string, std::string &result, const uint32_t len = 0) {
    if (not checkStringForValidBase64(string, len)) {
        return false;
    }

    size_t padding = 0;
    if (string[string.size() - 1] == '=') {
        padding++;
        if (string[string.size() - 2] == '=') {
            padding++;
        }
    }

    size_t dataSize = string.size() - padding;
    size_t sizeInBytes = ceil(dataSize / 4) * 3 - padding;
    result.reserve(sizeInBytes);

    constexpr char lookupTable[256] = {
        -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
        -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
        -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, 62, -1, -1, -1, 63,
        52, 53, 54, 55, 56, 57, 58, 59, 60, 61, -1, -1, -1, 0, -1, -1,
        -1, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14,
        15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, -1, -1, -1, -1, -1,
        -1, 26, 27, 28, 29, 30, 31, 32, 33, 34, 35, 36, 37, 38, 39, 40,
        41, 42, 43, 44, 45, 46, 47, 48, 49, 50, 51, -1, -1, -1, -1, -1,
        -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
        -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
        -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
        -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
        -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
        -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
        -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
        -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    };

    int buffer = 0;
    int bitsTillDump = -8;
    for (size_t i = 0; i < dataSize; i++) {
        buffer = (buffer << 6) | lookupTable[string[i]];
        bitsTillDump += 6;
        if (bitsTillDump >= 0) {
            result.push_back(static_cast<char>((buffer >> bitsTillDump) & 0xFF));
            bitsTillDump -= 8;
        }
    }

    return true;
}

inline int64_t stringToTimeInterval(std::string string) {
    std::vector<std::string> values = splitString(string, ':');

    if (values.size() != 4) {
        RM_LOG(RM_LOG_LEVEL_PREFIX_ERROR, RM_LOG_AUTO_PREFIX, fmt::format("Failed to parse string (\"{}\") as a time interval: found {} values instead of 4. Note: expected format is \"DD:hh:mm:ss\"", string, values.size()));
        return -1;
    }

    return (std::time_t) (std::stoi(values[0]) * 86400 + std::stoi(values[1]) * 3600 + std::stoi(values[2]) * 60 + std::stoi(values[3]));
}

inline std::time_t iso8601ToUnixtime(std::string iso8601) {
    if (iso8601.length() != 20) {
        RM_LOG(RM_LOG_LEVEL_PREFIX_ERROR, RM_LOG_AUTO_PREFIX, fmt::format("Failed to parse string (\"{}\") as a datetime. Note: expected format is \"YYYY-MM-DDThh:mm:ssZ\" (see ISO 8601)", iso8601));
        return -1;
    }

    tm t{};
    if (!strptime(iso8601.c_str(), "%FT%TZ", &t)) {
        return -1;
    }
    return mktime(&t);
}

inline std::string unixtimeToIso8601(std::time_t unixtime) {
    char buffer[20];
    strftime(buffer, 20, "%FT%TZ", gmtime(&unixtime));
    return std::string(buffer) + "Z";
}
