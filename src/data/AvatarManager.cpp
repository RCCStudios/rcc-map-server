#include "AvatarManager.h"

#include "../server/Server.h"
#include "../common.h"

#include <fstream>
#include <chrono>
#include <filesystem>

std::unique_ptr<AvatarManager> AvatarManager::singletonInstance = nullptr;
bool AvatarManager::isInitialized = false;

int AvatarManager::init() {
    RM_LOG(RM_LOG_LEVEL_PREFIX_INFO, RM_LOG_AUTO_PREFIX, "Initializing AvatarManager object");

    if (isInitialized) {
        RM_LOG(RM_LOG_LEVEL_PREFIX_ERROR, RM_LOG_AUTO_PREFIX, "Cannot initialize a AvatarManager object since it is already initialized");
        return RM_ERROR_CODE_ALREADY_INITIALIZED;
    }

    isInitialized = true;
    parentServer = Server::getInstance();

    if (not(std::filesystem::exists(parentServer->config.avatarDirPath) && std::filesystem::is_directory(parentServer->config.avatarDirPath))) {
        RM_LOG(RM_LOG_LEVEL_PREFIX_WARN, RM_LOG_AUTO_PREFIX, fmt::format("No avtar directory found. A new one will be created at path \"{}\"", parentServer->config.avatarDirPath));

        try {
            std::filesystem::create_directory(parentServer->config.avatarDirPath);
        } catch (std::exception &e) {
            RM_LOG(RM_LOG_LEVEL_PREFIX_ERROR, RM_LOG_AUTO_PREFIX, fmt::format("Failed to create directory: {}", e.what()));
            return RM_ERROR_CODE_LIB_STD;
        }
    }

    RM_LOG(RM_LOG_LEVEL_PREFIX_INFO, RM_LOG_AUTO_PREFIX, "Initializing SQLite DB");

    if (not std::filesystem::exists(parentServer->config.avatarDbPath)) {
        RM_LOG(RM_LOG_LEVEL_PREFIX_WARN, RM_LOG_AUTO_PREFIX, fmt::format("No avatar database file found. A new one will be created at path \"{}\"", parentServer->config.avatarDbPath));

        try {
            std::filesystem::create_directory(std::filesystem::path(parentServer->config.avatarDbPath).parent_path());
            db = std::make_unique<SQLite::Database>(parentServer->config.avatarDbPath, SQLite::OPEN_READWRITE | SQLite::OPEN_CREATE);
            db->exec(R"(CREATE TABLE "avatars" ("userIDX" INTEGER, "userIDY" INTEGER, "avatarIDX" INTEGER, "avatarIDY" INTEGER, "timestamp" INTEGER, PRIMARY KEY("userIDX", "userIDY"), UNIQUE("avatarIDX", "avatarIDY")))");
        } catch (std::exception &e) {
            RM_LOG(RM_LOG_LEVEL_PREFIX_ERROR, RM_LOG_AUTO_PREFIX, fmt::format("Failed to create db: {}", e.what()));
            return RM_ERROR_CODE_LIB_SQLITE;
        }
    } else {
        db = std::make_unique<SQLite::Database>(parentServer->config.avatarDbPath, SQLite::OPEN_READWRITE);
    }

    RM_LOG(RM_LOG_LEVEL_PREFIX_INFO, RM_LOG_AUTO_PREFIX, "SQLite DB initialized");
    RM_LOG(RM_LOG_LEVEL_PREFIX_INFO, RM_LOG_AUTO_PREFIX, "Precompiling queries");

    try {
        checkExistenceByUserIDQuery = std::make_unique<SQLite::Statement>(*db, "SELECT 1 FROM avatars WHERE userIDX = ? and userIDY = ?");
        checkExistenceByAvatarIDQuery = std::make_unique<SQLite::Statement>(*db, "SELECT 1 FROM avatars WHERE avatarIDX = ? and avatarIDY = ?");

        getAvatarIDByUserIDQuery = std::make_unique<SQLite::Statement>(*db, "SELECT avatarIDX, avatarIDY FROM avatars WHERE userIDX = ? and userIDY = ?");

        updateAvatarByUserIDQuery = std::make_unique<SQLite::Statement>(*db, "UPDATE avatars SET avatarIDX = ?, avatarIDY = ?, timestamp = ? WHERE userIDX = ? AND userIDY = ?");
        insertAvatarByUserIDQuery = std::make_unique<SQLite::Statement>(*db, "INSERT INTO avatars (userIDX, userIDY, avatarIDX, avatarIDY, timestamp) VALUES (?, ?, ?, ?, ?)");

        removeAvatarByUserIDQuery = std::make_unique<SQLite::Statement>(*db, "DELETE FROM avatars WHERE userIDX = ? and userIDY = ?");
    } catch (std::exception &e) {
        RM_LOG(RM_LOG_LEVEL_PREFIX_ERROR, RM_LOG_AUTO_PREFIX, fmt::format("Failed to precompile queries: {}", e.what()));
        return RM_ERROR_CODE_LIB_SQLITE;
    }
    RM_LOG(RM_LOG_LEVEL_PREFIX_INFO, RM_LOG_AUTO_PREFIX, "Queries precompiled");
    RM_LOG(RM_LOG_LEVEL_PREFIX_INFO, RM_LOG_AUTO_PREFIX, "Doing initial lookup");

    for (const std::filesystem::directory_entry &file: std::filesystem::directory_iterator(parentServer->config.avatarDirPath)) {
        const std::filesystem::path &filePath = file.path();

        if (filePath.extension() != ".jpg") {
            RM_LOG(RM_LOG_LEVEL_PREFIX_WARN, RM_LOG_AUTO_PREFIX, fmt::format("Wrong file extension for \"{}\", must be .jpg", filePath.filename().string()));
            continue;
        }

        const std::string stem = filePath.stem().string();
        if (not checkStringForValidUUID(stem)) {
            RM_LOG(RM_LOG_LEVEL_PREFIX_WARN, RM_LOG_AUTO_PREFIX, fmt::format("Wrong file name for \"{}\", must be a valid UUID, deleting", filePath.filename().string()));
            try {
                std::filesystem::remove(filePath);
            } catch (std::exception &e) {
                RM_LOG(RM_LOG_LEVEL_PREFIX_ERROR, RM_LOG_AUTO_PREFIX, fmt::format("Failed to remove file \"{}\": {}", filePath.string(), e.what()));
                return RM_HTTP_CODE_INTERNAL_ERROR;
            }
            continue;
        }

        if (UUIDv4::UUID avatarID = UUIDv4::UUID::fromStrFactory(stem); checkExistenceByAvatarID(avatarID) == RM_HTTP_CODE_NOT_FOUND) {
            RM_LOG(RM_LOG_LEVEL_PREFIX_WARN, RM_LOG_AUTO_PREFIX, fmt::format("Found dangling avatar file (\"{}\"), deleting", filePath.filename().string()));
            try {
                std::filesystem::remove(filePath);
            } catch (std::exception &e) {
                RM_LOG(RM_LOG_LEVEL_PREFIX_ERROR, RM_LOG_AUTO_PREFIX, fmt::format("Failed to remove file \"{}\": {}", filePath.string(), e.what()));
                return RM_HTTP_CODE_INTERNAL_ERROR;
            }
        }
    }

    try {
        SQLite::Statement initialLookupQuery(*db, "SELECT userIDX, userIDY, avatarIDX, avatarIDY FROM avatars");

        while (initialLookupQuery.executeStep()) {
            UUIDv4::UUID userID(initialLookupQuery.getColumn(0).getInt64(), initialLookupQuery.getColumn(1).getInt64());
            UUIDv4::UUID avatarID(initialLookupQuery.getColumn(2).getInt64(), initialLookupQuery.getColumn(3).getInt64());

            if (not std::filesystem::exists(parentServer->config.avatarDirPath + avatarID.str() + ".jpg")) {
                RM_LOG(RM_LOG_LEVEL_PREFIX_WARN, RM_LOG_AUTO_PREFIX, fmt::format("Found no avatar file with id {}, deleting corresponding database entry", avatarID.str()));
                removeAvatarByUserIDQuery->bind(1, initialLookupQuery.getColumn(0).getInt64());
                removeAvatarByUserIDQuery->bind(2, initialLookupQuery.getColumn(1).getInt64());
                removeAvatarByUserIDQuery->exec();
                removeAvatarByUserIDQuery->reset();
            }
        }
    } catch (std::exception &e) {
        RM_LOG(RM_LOG_LEVEL_PREFIX_ERROR, RM_LOG_AUTO_PREFIX, fmt::format("Failed to perform initial lookup: caught SQLIte exception: {}", e.what()));
        return RM_ERROR_CODE_LIB_SQLITE;
    }

    RM_LOG(RM_LOG_LEVEL_PREFIX_INFO, RM_LOG_AUTO_PREFIX, "AvatarManager object initialized");

    return 0;
}

int AvatarManager::destroy() {
    RM_LOG(RM_LOG_LEVEL_PREFIX_INFO, RM_LOG_AUTO_PREFIX, "Destroying AvatarManager object");

    if (not isInitialized) {
        RM_LOG(RM_LOG_LEVEL_PREFIX_ERROR, RM_LOG_AUTO_PREFIX, "Cannot destroy a AvatarManager object since it is not initialized");
        return RM_ERROR_CODE_NOT_INITIALIZED;
    }

    isInitialized = false;

    RM_LOG(RM_LOG_LEVEL_PREFIX_INFO, RM_LOG_AUTO_PREFIX, "AvatarManager object destroyed");

    return 0;
}

int AvatarManager::checkExistenceByUserID(const UUIDv4::UUID &userID) {
#ifdef RM_DEBUG
    beginElapsedTimer();
#endif

    int64_t idX, idY;
    unpackUUID(userID, idX, idY);

    int responseCode = RM_HTTP_CODE_OK;

    try {
        checkExistenceByUserIDQuery->bind(1, idX);
        checkExistenceByUserIDQuery->bind(2, idY);
        if (not checkExistenceByUserIDQuery->executeStep()) {
            responseCode = RM_HTTP_CODE_NOT_FOUND;
        }
    } catch (std::exception &e) {
        RM_LOG(RM_LOG_LEVEL_PREFIX_ERROR, RM_LOG_AUTO_PREFIX, fmt::format("Failed to find user with id {}: caught SQLIte exception: {}", userID.str(), e.what()));
        responseCode = RM_HTTP_CODE_INTERNAL_ERROR;
    }

    checkExistenceByUserIDQuery->tryReset();

    RM_LOG_DEBUG(RM_LOG_LEVEL_PREFIX_DEBUG, RM_LOG_AUTO_PREFIX, fmt::format("Call done in {}ns; id = {}", endElapsedTimer(), userID.str()));

    return responseCode;
}

int AvatarManager::checkExistenceByAvatarID(const UUIDv4::UUID &avatarID) {
#ifdef RM_DEBUG
    beginElapsedTimer();
#endif

    int64_t idX, idY;
    unpackUUID(avatarID, idX, idY);

    int responseCode = RM_HTTP_CODE_OK;

    try {
        checkExistenceByAvatarIDQuery->bind(1, idX);
        checkExistenceByAvatarIDQuery->bind(2, idY);
        if (not checkExistenceByAvatarIDQuery->executeStep()) {
            responseCode = RM_HTTP_CODE_NOT_FOUND;
        }
    } catch (std::exception &e) {
        RM_LOG(RM_LOG_LEVEL_PREFIX_ERROR, RM_LOG_AUTO_PREFIX, fmt::format("Failed to find avatar with id {}: caught SQLIte exception: {}", avatarID.str(), e.what()));
        responseCode = RM_HTTP_CODE_INTERNAL_ERROR;
    }

    checkExistenceByAvatarIDQuery->tryReset();

    RM_LOG_DEBUG(RM_LOG_LEVEL_PREFIX_DEBUG, RM_LOG_AUTO_PREFIX, fmt::format("Call done in {}ns; id = {}", endElapsedTimer(), avatarID.str()));

    return responseCode;
}


int AvatarManager::getAvatarIDByUserID(Avatar &avatar) {
#ifdef RM_DEBUG
    beginElapsedTimer();
#endif

    int responseCode = RM_HTTP_CODE_OK;
    if ((responseCode = checkExistenceByUserID(avatar.userID)) != RM_HTTP_CODE_OK) {
        return responseCode;
    }

    int64_t userIdX, userIdY;
    unpackUUID(avatar.userID, userIdX, userIdY);

    try {
        getAvatarIDByUserIDQuery->bind(1, userIdX);
        getAvatarIDByUserIDQuery->bind(2, userIdY);
        getAvatarIDByUserIDQuery->executeStep();

        avatar.avatarID = UUIDv4::UUID(getAvatarIDByUserIDQuery->getColumn(0).getInt64(), getAvatarIDByUserIDQuery->getColumn(1).getInt64());
    } catch (const std::exception &e) {
        RM_LOG(RM_LOG_LEVEL_PREFIX_ERROR, RM_LOG_AUTO_PREFIX, fmt::format("Failed to get avatar id with user id {}: caught SQLIte exception: {}", avatar.userID.str(), e.what()));
        responseCode = RM_HTTP_CODE_INTERNAL_ERROR;
    }

    getAvatarIDByUserIDQuery->tryReset();

    RM_LOG_DEBUG(RM_LOG_LEVEL_PREFIX_DEBUG, RM_LOG_AUTO_PREFIX, fmt::format("Call done in {}ns; id = {}", endElapsedTimer(), avatar.userID.str()));

    return responseCode;
}

int AvatarManager::getAvatarByAvatarID(Avatar &avatar) {
#ifdef RM_DEBUG
    beginElapsedTimer();
#endif

    int responseCode = RM_HTTP_CODE_OK;
    if ((responseCode = checkExistenceByAvatarID(avatar.avatarID)) != RM_HTTP_CODE_OK) {
        return responseCode;
    }

    const std::string path = parentServer->config.avatarDirPath + avatar.avatarID.str() + ".jpg";

    if (not std::filesystem::exists(path)) {
        RM_LOG(RM_LOG_LEVEL_PREFIX_ERROR, RM_LOG_AUTO_PREFIX, fmt::format("Failed to read file \"{}\": file not found", path));
        return RM_HTTP_CODE_INTERNAL_ERROR; // shouldn't have reached that branch, cuz if there is not such file there is no corresponding database entry as well. so we return 500 (not 404)
    }

    try {
        std::fstream file(path, std::ios::in | std::ios::binary | std::ios::ate);
        const uint32_t fileSize = file.tellg();
        file.seekg(0, std::ios::beg);
        avatar.data.resize(fileSize);
        file.read(&avatar.data[0], fileSize);
        file.close();
    } catch (std::runtime_error &e) {
        RM_LOG(RM_LOG_LEVEL_PREFIX_ERROR, RM_LOG_AUTO_PREFIX, fmt::format("Failed to read file \"{}\": {}", path, e.what()));
        return RM_HTTP_CODE_INTERNAL_ERROR;
    }

    RM_LOG_DEBUG(RM_LOG_LEVEL_PREFIX_DEBUG, RM_LOG_AUTO_PREFIX, fmt::format("Call done in {}ns; id = {}", endElapsedTimer(), avatar.avatarID.str()));

    return responseCode;
}

int AvatarManager::putAvatarByUserID(Avatar &avatar) {
#ifdef RM_DEBUG
    beginElapsedTimer();
#endif

    const bool exists = getAvatarIDByUserID(avatar) == RM_HTTP_CODE_OK;

    const UUIDv4::UUID prevAvatarID = avatar.avatarID;
    avatar.avatarID = UUIDGenerator.getUUID();

    try {
        std::fstream file(parentServer->config.avatarDirPath + avatar.avatarID.str() + ".jpg", std::ios::out | std::ios::binary | std::ios::ate);
        file << avatar.data;
        file.close();
    } catch (std::runtime_error &e) {
        RM_LOG(RM_LOG_LEVEL_PREFIX_ERROR, RM_LOG_AUTO_PREFIX, fmt::format("Failed to perform avatar update for user \"{}\": {}", avatar.userID.str(), e.what()));
        return RM_HTTP_CODE_INTERNAL_ERROR;
    }

    int64_t userIDX, userIDY;
    unpackUUID(avatar.userID, userIDX, userIDY);
    int64_t avatarIDX, avatarIDY;
    unpackUUID(avatar.avatarID, avatarIDX, avatarIDY);

    int responseCode = RM_HTTP_CODE_OK;

    try {
        if (exists) {
            updateAvatarByUserIDQuery->bind(1, avatarIDX);
            updateAvatarByUserIDQuery->bind(2, avatarIDY);
            updateAvatarByUserIDQuery->bind(3, time(nullptr));
            updateAvatarByUserIDQuery->bind(4, userIDX);
            updateAvatarByUserIDQuery->bind(5, userIDY);
            updateAvatarByUserIDQuery->exec();
        } else {
            insertAvatarByUserIDQuery->bind(1, userIDX);
            insertAvatarByUserIDQuery->bind(2, userIDY);
            insertAvatarByUserIDQuery->bind(3, avatarIDX);
            insertAvatarByUserIDQuery->bind(4, avatarIDY);
            insertAvatarByUserIDQuery->bind(5, time(nullptr));
            insertAvatarByUserIDQuery->exec();
        }
    } catch (std::exception &e) {
        RM_LOG(RM_LOG_LEVEL_PREFIX_ERROR, RM_LOG_AUTO_PREFIX, fmt::format("Failed to perform avatar update for user {}: caught SQLIte exception: {}", avatar.userID.str(), e.what()));
        responseCode = RM_HTTP_CODE_INTERNAL_ERROR;
    }

    if (exists) {
        updateAvatarByUserIDQuery->tryReset();
        try {
            std::filesystem::remove(parentServer->config.avatarDirPath + prevAvatarID.str() + ".jpg");
        } catch (std::runtime_error &e) {
            RM_LOG(RM_LOG_LEVEL_PREFIX_ERROR, RM_LOG_AUTO_PREFIX, fmt::format("Failed to perform avatar update for user \"{}\": {}", avatar.userID.str(), e.what()));
            return RM_HTTP_CODE_INTERNAL_ERROR;
        }
    } else {
        insertAvatarByUserIDQuery->tryReset();
    }

    RM_LOG_DEBUG(RM_LOG_LEVEL_PREFIX_DEBUG, RM_LOG_AUTO_PREFIX, fmt::format("Call done in {}ns; id = {}", endElapsedTimer(), avatar.userID.str()));

    return responseCode;
}

int AvatarManager::removeAvatarByUserID(const UUIDv4::UUID &userID) {
#ifdef RM_DEBUG
    beginElapsedTimer();
#endif

    Avatar avatar{.userID = userID};

    int responseCode = RM_HTTP_CODE_OK;
    if ((responseCode = getAvatarIDByUserID(avatar)) != RM_HTTP_CODE_OK) {
        return responseCode;
    }

    int64_t userIDX, userIDY;
    unpackUUID(avatar.userID, userIDX, userIDY);

    try {
        removeAvatarByUserIDQuery->bind(1, userIDX);
        removeAvatarByUserIDQuery->bind(2, userIDY);
        removeAvatarByUserIDQuery->exec();
    } catch (std::exception &e) {
        RM_LOG(RM_LOG_LEVEL_PREFIX_ERROR, RM_LOG_AUTO_PREFIX, fmt::format("Failed to remove avatar for user {}: caught SQLite exception: {}", avatar.userID.str(), e.what()));
        return RM_HTTP_CODE_INTERNAL_ERROR;
    }

    removeAvatarByUserIDQuery->tryReset();

    const std::string path = parentServer->config.avatarDirPath + avatar.avatarID.str() + ".jpg";

    try {
        std::filesystem::remove(path);
    } catch (std::exception &e) {
        RM_LOG(RM_LOG_LEVEL_PREFIX_ERROR, RM_LOG_AUTO_PREFIX, fmt::format("Failed to remove file \"{}\": {}", path, e.what()));
        return RM_HTTP_CODE_INTERNAL_ERROR;
    }

    RM_LOG_DEBUG(RM_LOG_LEVEL_PREFIX_DEBUG, RM_LOG_AUTO_PREFIX, fmt::format("Call done in {}ns; id = {}", endElapsedTimer(), avatar.userID.str()));

    return RM_HTTP_CODE_OK;
}
