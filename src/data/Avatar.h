#pragma once

#include <uuid_v4.h>
#include <string>
#include <ctime>

struct Avatar {
    UUIDv4::UUID userID;
    UUIDv4::UUID avatarID;

    std::time_t timestamp = 0;

    std::string data;
};
