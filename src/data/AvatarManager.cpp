#include "AvatarManager.h"

#include "../server/Server.h"
#include "../common.h"

#include <fstream>
#include <chrono>
#include <filesystem>
#include <algorithm>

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

    RM_LOG(RM_LOG_LEVEL_PREFIX_INFO, RM_LOG_AUTO_PREFIX, "Doing initial lookup");

    if (not (std::filesystem::exists(parentServer->config.avatarDirPath) && std::filesystem::is_directory(parentServer->config.avatarDirPath))) {
        RM_LOG(RM_LOG_LEVEL_PREFIX_WARN, RM_LOG_AUTO_PREFIX, fmt::format("No avtar directory found. A new one will be created at path \"{}\"", parentServer->config.avatarDirPath));

        try {
            std::filesystem::create_directory(parentServer->config.avatarDirPath);
        } catch (std::exception &e) {
            RM_LOG(RM_LOG_LEVEL_PREFIX_ERROR, RM_LOG_AUTO_PREFIX, fmt::format("Failed to create directory: {}", e.what()));
            return RM_ERROR_CODE_LIB_STD;
        }
    }

    try {
        for (const std::filesystem::directory_entry &file: std::filesystem::directory_iterator(parentServer->config.avatarDirPath)) {
            std::filesystem::path filePath = file.path();

            if (filePath.extension() == ".jpeg") {
                RM_LOG(RM_LOG_LEVEL_PREFIX_INFO, RM_LOG_AUTO_PREFIX, fmt::format("Replacing \"{}\" with .jpg equivalent", filePath.filename().string()));
                std::filesystem::rename(filePath, filePath.replace_extension(".jpg"));
            } else if (filePath.extension() != ".jpg") {
                RM_LOG(RM_LOG_LEVEL_PREFIX_WARN, RM_LOG_AUTO_PREFIX, fmt::format("Wrong file extension for \"{}\", must be .jpg or .jpeg", filePath.filename().string()));
                continue;
            }

            if (not checkStringForValidUUID(filePath.stem().string())) {
                RM_LOG(RM_LOG_LEVEL_PREFIX_WARN, RM_LOG_AUTO_PREFIX, fmt::format("Wrong file name for \"{}\", must be a valid UUID", filePath.filename().string()));
                continue;
            }

            files.push_back(UUIDv4::UUID::fromStrFactory(filePath.stem().string()));
        }
    } catch (std::filesystem::filesystem_error &e) {
        RM_LOG(RM_LOG_LEVEL_PREFIX_ERROR, RM_LOG_AUTO_PREFIX, fmt::format("Failed to iterate through directory: {}", e.what()));
        return RM_ERROR_CODE_LIB_STD;
    }

    RM_LOG(RM_LOG_LEVEL_PREFIX_INFO, RM_LOG_AUTO_PREFIX, fmt::format("Initial lookup done, registered {} avatar files", files.size()));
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

int AvatarManager::checkExistence(const UUIDv4::UUID &uuid, bool &success) {
#ifdef RM_DEBUG
    beginElapsedTimer();
#endif

    success = std::ranges::find(files, uuid) != files.end();

    RM_LOG_DEBUG(RM_LOG_LEVEL_PREFIX_DEBUG, RM_LOG_AUTO_PREFIX, fmt::format("Call done in {}ns; id = {}", endElapsedTimer(), uuid.str()));

    if (success) {
        return RM_HTTP_CODE_OK;
    }
    return RM_HTTP_CODE_NOT_FOUND;
}

int AvatarManager::get(const UUIDv4::UUID &uuid, std::string &data) {
#ifdef RM_DEBUG
    beginElapsedTimer();
#endif

    if (std::ranges::find(files, uuid) == files.end()) {
        return RM_HTTP_CODE_NOT_FOUND;
    }
    const std::string path = parentServer->config.avatarDirPath + "/" + uuid.str() + ".jpg";

    try {
        std::fstream file(path, std::ios::in | std::ios::binary | std::ios::ate);
        const uint32_t fileSize = file.tellg();
        file.seekg(0, std::ios::beg);
        data.resize(fileSize);
        file.read(&data[0], fileSize);
        file.close();
    } catch (std::runtime_error &e) {
        RM_LOG(RM_LOG_LEVEL_PREFIX_ERROR, RM_LOG_AUTO_PREFIX, fmt::format("Failed to read file \"{}\": {}", path, e.what()));
        return RM_HTTP_CODE_INTERNAL_ERROR;
    }

    RM_LOG_DEBUG(RM_LOG_LEVEL_PREFIX_DEBUG, RM_LOG_AUTO_PREFIX, fmt::format("Call done in {}ns; id = {}", endElapsedTimer(), uuid.str()));

    return RM_HTTP_CODE_OK;
}

int AvatarManager::put(const UUIDv4::UUID &uuid, const std::string &data) {
#ifdef RM_DEBUG
    beginElapsedTimer();
#endif

    const bool exists = std::ranges::find(files, uuid) != files.end();
    const std::string path = parentServer->config.avatarDirPath + "/" + uuid.str() + ".jpg";

    try {
        if (exists) {
            std::filesystem::remove(path);
        }

        std::fstream file(path, std::ios::out | std::ios::binary | std::ios::ate);
        file << data << std::endl;
        file.close();
    } catch (std::runtime_error &e) {
        RM_LOG(RM_LOG_LEVEL_PREFIX_ERROR, RM_LOG_AUTO_PREFIX, fmt::format("Failed to write to file \"{}\": {}", path, e.what()));
        return RM_HTTP_CODE_INTERNAL_ERROR;
    }

    if (not exists) {
        files.push_back(uuid);
    }

    RM_LOG_DEBUG(RM_LOG_LEVEL_PREFIX_DEBUG, RM_LOG_AUTO_PREFIX, fmt::format("Call done in {}ns; id = {}", endElapsedTimer(), uuid.str()));

    return RM_HTTP_CODE_OK;
}

int AvatarManager::remove(const UUIDv4::UUID &uuid) {
#ifdef RM_DEBUG
    beginElapsedTimer();
#endif

    const std::string path = parentServer->config.avatarDirPath + "/" + uuid.str() + ".jpg";

    if (std::ranges::find(files, uuid) != files.end()) {
        try {
            std::filesystem::remove(path);
            files.remove(uuid);
        } catch (
            std::runtime_error &e) {
            RM_LOG(RM_LOG_LEVEL_PREFIX_ERROR, RM_LOG_AUTO_PREFIX, fmt::format("Failed to remove file \"{}\": {}", path, e.what()));
            return RM_HTTP_CODE_INTERNAL_ERROR;
        }
    }

    RM_LOG_DEBUG(RM_LOG_LEVEL_PREFIX_DEBUG, RM_LOG_AUTO_PREFIX, fmt::format("Call done in {}ns; id = {}", endElapsedTimer(), uuid.str()));

    return RM_HTTP_CODE_OK;
}
