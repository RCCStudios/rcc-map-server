#pragma once

#include "../common.h"

#include <uuid_v4.h>

#include <string>
#include <chrono>
#include <list>

class Server;

class AvatarManager {
    RM_DECLARE_SINGLETON(AvatarManager)

private:
    std::list<UUIDv4::UUID> files;

    Server* parentServer = nullptr;
    int code = 0;

#ifdef RM_DEBUG
    std::chrono::steady_clock::time_point begin;

    void beginElapsedTimer() {
        begin = std::chrono::steady_clock::now();
    }

    [[nodiscard]] int endElapsedTimer() const {
        return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - begin).count();
    }
#endif

public:
    int checkExistence(const UUIDv4::UUID &uuid, bool &success);
    int get(const UUIDv4::UUID& uuid, std::string &data);
    int put(const UUIDv4::UUID& uuid, const std::string& data);
    int remove(const UUIDv4::UUID& uuid);
};