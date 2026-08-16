#pragma once

#include "../common.h"
#include "Avatar.h"

#include <SQLiteCpp/SQLiteCpp.h>
#include <uuid_v4.h>

#include <string>
#include <chrono>

class Server;

class AvatarManager {
    RM_DECLARE_SINGLETON(AvatarManager)

private:
    std::unique_ptr<SQLite::Database> db;

    UUIDv4::UUIDGenerator<std::mt19937_64> UUIDGenerator;

    std::unique_ptr<SQLite::Statement> checkExistenceByUserIDQuery;
    std::unique_ptr<SQLite::Statement> checkExistenceByAvatarIDQuery;

    std::unique_ptr<SQLite::Statement> getAvatarIDByUserIDQuery;

    std::unique_ptr<SQLite::Statement> updateAvatarByUserIDQuery;
    std::unique_ptr<SQLite::Statement> insertAvatarByUserIDQuery;
    std::unique_ptr<SQLite::Statement> removeAvatarByUserIDQuery;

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
    int checkExistenceByUserID(const UUIDv4::UUID &userID);
    int checkExistenceByAvatarID(const UUIDv4::UUID &avatarID);

    int getAvatarIDByUserID(Avatar &avatar);

    int getAvatarByAvatarID(Avatar &avatar);
    int putAvatarByUserID(Avatar &avatar);
    int removeAvatarByUserID(const UUIDv4::UUID &userID);
};