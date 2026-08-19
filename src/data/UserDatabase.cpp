#include "UserDatabase.h"

#include "../server/Server.h"
#include "../common.h"

std::unique_ptr<UserDatabase> UserDatabase::singletonInstance = nullptr;
bool UserDatabase::isInitialized = false;

int UserDatabase::init() {
    RM_LOG(RM_LOG_LEVEL_PREFIX_INFO, RM_LOG_AUTO_PREFIX, "Initializing UserDatabase object");

    if (isInitialized) {
        RM_LOG(RM_LOG_LEVEL_PREFIX_ERROR, RM_LOG_AUTO_PREFIX, "Cannot initialize a UserDatabase object since it is already initialized");
        return RM_ERROR_CODE_ALREADY_INITIALIZED;
    }

    isInitialized = true;
    parentServer = Server::getInstance();

    RM_LOG(RM_LOG_LEVEL_PREFIX_INFO, RM_LOG_AUTO_PREFIX, "Initializing OTP pool");

    otpPool = std::make_unique<OTPPool>(parentServer->config.otpRegistrationPoolMaxSize, parentServer->config.otpRegistrationTimeToLive);

    RM_LOG(RM_LOG_LEVEL_PREFIX_INFO, RM_LOG_AUTO_PREFIX, "OTP pool initialized");
    RM_LOG(RM_LOG_LEVEL_PREFIX_INFO, RM_LOG_AUTO_PREFIX, "Initializing SQLite DB");

    if (not std::filesystem::exists(parentServer->config.userDbPath)) {
        RM_LOG(RM_LOG_LEVEL_PREFIX_WARN, RM_LOG_AUTO_PREFIX, fmt::format("No user database file found. A new one will be created at path \"{}\"", parentServer->config.userDbPath));

        try {
            std::filesystem::create_directory(std::filesystem::path(parentServer->config.userDbPath).parent_path());
            db = std::make_unique<SQLite::Database>(parentServer->config.userDbPath, SQLite::OPEN_READWRITE | SQLite::OPEN_CREATE);

            std::stringstream stream;
            stream << R"(CREATE TABLE "users" ("tokenX" INTEGER, "tokenY" INTEGER, "idX" INTEGER, "idY" INTEGER, )";
            for (const auto &prop: Profile::schema) {
                stream << "\"" << prop.name << "\" TEXT, \"";
            }
            for (const auto &prop: Telemetry::schema) {
                stream << "\"" << prop.name << "\" INTEGER, \"" << prop.name << "TS\" INTEGER, ";
            }
            stream << R"(PRIMARY KEY("tokenX", "tokenY"), UNIQUE("idX", "idY")))";

            RM_LOG_DEBUG(RM_LOG_LEVEL_PREFIX_DEBUG, RM_LOG_AUTO_PREFIX, fmt::format("DB create table query: {}", stream.str()));

            db->exec(stream.str());
        } catch (std::exception &e) {
            RM_LOG(RM_LOG_LEVEL_PREFIX_ERROR, RM_LOG_AUTO_PREFIX, fmt::format("Failed to create db: {}", e.what()));
            return RM_ERROR_CODE_LIB_SQLITE;
        }
    } else {
        db = std::make_unique<SQLite::Database>(parentServer->config.userDbPath, SQLite::OPEN_READWRITE);
    }

    RM_LOG(RM_LOG_LEVEL_PREFIX_INFO, RM_LOG_AUTO_PREFIX, "SQLite DB initialized");
    RM_LOG(RM_LOG_LEVEL_PREFIX_INFO, RM_LOG_AUTO_PREFIX, "Precompiling queries");

    try {
        std::stringstream profileStream;
        for (const auto &prop: Profile::schema) {
            profileStream << prop.name << ", ";
        }
        std::string profileSchemaString = profileStream.str();
        if (not Profile::schema.empty()) {
            profileSchemaString = profileSchemaString.substr(0, profileSchemaString.size() - 2); // goofy ahh last comma workaround, again
        }

        RM_LOG(RM_LOG_LEVEL_PREFIX_DEBUG, RM_LOG_AUTO_PREFIX, fmt::format("Profile schema: {}", profileSchemaString));

        std::stringstream telemetryStream;
        for (const auto &prop: Telemetry::schema) {
            telemetryStream << prop.name << ", " << prop.name << "TS, ";
        }
        std::string telemetrySchemaString = telemetryStream.str();
        if (not Telemetry::schema.empty()) {
            telemetrySchemaString = telemetrySchemaString.substr(0, telemetrySchemaString.size() - 2); // goofy ahh last comma workaround
        }

        RM_LOG(RM_LOG_LEVEL_PREFIX_DEBUG, RM_LOG_AUTO_PREFIX, fmt::format("Telemetry schema: {}", telemetrySchemaString));

        validateUserQuery = std::make_unique<SQLite::Statement>(*db, "SELECT 1 FROM users WHERE tokenX = ? and tokenY = ?");

        finishUserRegistrationQuery = std::make_unique<SQLite::Statement>(*db, "INSERT INTO users (tokenX, tokenY, idX, idY) VALUES (?, ?, ?, ?)");

        getAllUsersQuery = std::make_unique<SQLite::Statement>(*db, "SELECT tokenX, tokenY, idX, idY, " + profileSchemaString + ", " + telemetrySchemaString + " FROM users");
        getUserByTokenQuery = std::make_unique<SQLite::Statement>(*db, "SELECT idX, idY, " + profileSchemaString + ", "  + telemetrySchemaString + " FROM users WHERE tokenX = ? and tokenY = ?");
        getUserIDByTokenQuery = std::make_unique<SQLite::Statement>(*db, "SELECT idX, idY FROM users WHERE tokenX = ? and tokenY = ?");

        removeUserByTokenQuery = std::make_unique<SQLite::Statement>(*db, "DELETE FROM users WHERE tokenX = ? and tokenY = ?");
    } catch (std::exception &e) {
        RM_LOG(RM_LOG_LEVEL_PREFIX_ERROR, RM_LOG_AUTO_PREFIX, fmt::format("Failed to precompile queries: {}", e.what()));
        return RM_ERROR_CODE_LIB_SQLITE;
    }
    RM_LOG(RM_LOG_LEVEL_PREFIX_INFO, RM_LOG_AUTO_PREFIX, "Queries precompiled");
    RM_LOG(RM_LOG_LEVEL_PREFIX_INFO, RM_LOG_AUTO_PREFIX, "UserDatabase object initialized");

    return 0;
}

int UserDatabase::destroy() {
    RM_LOG(RM_LOG_LEVEL_PREFIX_INFO, RM_LOG_AUTO_PREFIX, "Destroying UserDatabase object");

    if (not isInitialized) {
        RM_LOG(RM_LOG_LEVEL_PREFIX_ERROR, RM_LOG_AUTO_PREFIX, "Cannot destroy a UserDatabase object since it is not initialized");
        return RM_ERROR_CODE_NOT_INITIALIZED;
    }

    isInitialized = false;

    RM_LOG(RM_LOG_LEVEL_PREFIX_INFO, RM_LOG_AUTO_PREFIX, "UserDatabase object destroyed");

    return 0;
}

int UserDatabase::validateUser(const UUIDv4::UUID &token) {
#ifdef RM_DEBUG
    beginElapsedTimer();
#endif

    int64_t tokenX, tokenY;
    unpackUUID(token, tokenX, tokenY);

    int responseCode = RM_HTTP_CODE_OK;

    try {
        validateUserQuery->bind(1, tokenX);
        validateUserQuery->bind(2, tokenY);
        if (not validateUserQuery->executeStep()) {
            RM_LOG(RM_LOG_LEVEL_PREFIX_WARN, RM_LOG_AUTO_PREFIX, fmt::format("User validation failed with token {}: incorrect token. Somebody is trying to break in!", token.str()));
            responseCode = RM_HTTP_CODE_UNAUTHORIZED;
        }
    } catch (std::exception &e) {
        RM_LOG(RM_LOG_LEVEL_PREFIX_ERROR, RM_LOG_AUTO_PREFIX, fmt::format("Failed to find user with token {}: caught SQLIte exception: {}", token.str(), e.what()));
        responseCode = RM_HTTP_CODE_INTERNAL_ERROR;
    }

    validateUserQuery->tryReset();

    RM_LOG_DEBUG(RM_LOG_LEVEL_PREFIX_DEBUG, RM_LOG_AUTO_PREFIX, fmt::format("Call done in {}ns; token = {}", endElapsedTimer(), token.str()));

    return responseCode;
}

int UserDatabase::beginUserRegistration(OTP &otp) {
#ifdef RM_DEBUG
    beginElapsedTimer();
#endif

    if ((otp = otpPool->getOTP(UUIDGenerator.getUUID())) == 0) {
        RM_LOG(RM_LOG_LEVEL_PREFIX_ERROR, RM_LOG_AUTO_PREFIX, fmt::format("Failed to get a registration OTP"));
        return RM_HTTP_CODE_TOO_MANY_REQUESTS;
    }

    RM_LOG_DEBUG(RM_LOG_LEVEL_PREFIX_DEBUG, RM_LOG_AUTO_PREFIX, fmt::format("Call done in {}ns", endElapsedTimer()));
    return RM_HTTP_CODE_OK;
}

int UserDatabase::finishUserRegistration(OTP otp, User &user) {
#ifdef RM_DEBUG
    beginElapsedTimer();
#endif

    std::string strOtp;
    intToHexString(otp, strOtp);

    if ((user.token = otpPool->getToken(otp)) == UUIDv4::UUID(0, 0)) {
        RM_LOG(RM_LOG_LEVEL_PREFIX_ERROR, RM_LOG_AUTO_PREFIX, fmt::format("User registration failed with OTP {}: incorrect OTP. Somebody is trying to break in!", strOtp));
        return RM_HTTP_CODE_UNAUTHORIZED;
    }

    int64_t tokenX, tokenY;
    unpackUUID(user.token, tokenX, tokenY);

    user.id = UUIDGenerator.getUUID();
    int64_t idX, idY;
    unpackUUID(user.id, idX, idY);

    int responseCode = RM_HTTP_CODE_OK;

    try {
        finishUserRegistrationQuery->bind(1, tokenX);
        finishUserRegistrationQuery->bind(2, tokenY);
        finishUserRegistrationQuery->bind(3, idX);
        finishUserRegistrationQuery->bind(4, idY);
        finishUserRegistrationQuery->exec();
    } catch (std::exception &e) {
        RM_LOG(RM_LOG_LEVEL_PREFIX_ERROR, RM_LOG_AUTO_PREFIX, fmt::format("Failed to insert user with OTP {}: caught SQLIte exception: {}", strOtp, e.what()));
        responseCode = RM_HTTP_CODE_INTERNAL_ERROR;
    }

    finishUserRegistrationQuery->tryReset();

    if (responseCode == RM_HTTP_CODE_OK) {
        RM_LOG(RM_LOG_LEVEL_PREFIX_INFO, RM_LOG_AUTO_PREFIX, fmt::format("New user registered with OTP {} and token {}", strOtp, user.token.str()));
    }

    RM_LOG_DEBUG(RM_LOG_LEVEL_PREFIX_DEBUG, RM_LOG_AUTO_PREFIX, fmt::format("Call done in {}ns; OTP = {}", endElapsedTimer(), strOtp));

    return responseCode;
}

int UserDatabase::getAllUsers(std::vector<User> &users) {
#ifdef RM_DEBUG
    beginElapsedTimer();
#endif

    int responseCode = RM_HTTP_CODE_OK;

    try {
        while (getAllUsersQuery->executeStep()) {
            User user{};
            user.token = UUIDv4::UUID(getAllUsersQuery->getColumn(0).getInt64(), getAllUsersQuery->getColumn(1).getInt64());
            user.id = UUIDv4::UUID(getAllUsersQuery->getColumn(2).getInt64(), getAllUsersQuery->getColumn(3).getInt64());

            int currentColumnIndex = 4; // token & id take 4 columns in total (CHANGE IN CASE OF token / id REFACTOR OR ELSE THE ENTIRE FUNCTION WILL BREAK)

            for (const auto &prop: Profile::schema) {
                if (getAllUsersQuery->getColumn(currentColumnIndex).isNull()) {
                    user.profile.data.push_back({.name = prop.name});
                } else {
                    user.profile.data.push_back({getAllUsersQuery->getColumn(currentColumnIndex).getString(), prop.name});
                }
                currentColumnIndex++;
            }

            for (const auto &prop: Telemetry::schema) {
                if (getAllUsersQuery->getColumn(currentColumnIndex).isNull() or getAllUsersQuery->getColumn(currentColumnIndex + 1).isNull()) {
                    user.telemetry.data.push_back({.name = prop.name});
                } else {
                    user.telemetry.data.push_back({getAllUsersQuery->getColumn(currentColumnIndex).getInt64(), getAllUsersQuery->getColumn(currentColumnIndex + 1).getInt64(), prop.name, prop.type});
                }
                currentColumnIndex += 2; // value & TS are stored so increment by 2
            }

            users.push_back(user);
        }
    } catch (const std::exception &e) {
        RM_LOG(RM_LOG_LEVEL_PREFIX_ERROR, RM_LOG_AUTO_PREFIX, fmt::format("Failed to get users: caught SQLIte exception: {}", e.what()));
        responseCode = RM_HTTP_CODE_INTERNAL_ERROR;
    }

    getAllUsersQuery->tryReset();

    RM_LOG_DEBUG(RM_LOG_LEVEL_PREFIX_DEBUG, RM_LOG_AUTO_PREFIX, fmt::format("Call done in {}ns", endElapsedTimer()));

    return responseCode;
}

int UserDatabase::getUserByToken(User &user) {
#ifdef RM_DEBUG
    beginElapsedTimer();
#endif

    int64_t tokenX, tokenY;
    unpackUUID(user.token, tokenX, tokenY);

    int responseCode = RM_HTTP_CODE_OK;

    try {
        getUserByTokenQuery->bind(1, tokenX);
        getUserByTokenQuery->bind(2, tokenY);
        getUserByTokenQuery->executeStep();

        user.id = UUIDv4::UUID(getUserByTokenQuery->getColumn(0).getInt64(), getUserByTokenQuery->getColumn(1).getInt64());

        int currentColumnIndex = 2; // id takes 2 columns in total (CHANGE IN CASE OF token / id REFACTOR OR ELSE THE ENTIRE FUNCTION WILL BREAK)

        for (const auto &prop: Profile::schema) {
            if (getUserByTokenQuery->getColumn(currentColumnIndex).isNull()) {
                user.profile.data.push_back({.name = prop.name});
            } else {
                user.profile.data.push_back({getUserByTokenQuery->getColumn(currentColumnIndex).getString(), prop.name});
            }
            currentColumnIndex++;
        }

        for (const auto &prop: Telemetry::schema) {
            if (getUserByTokenQuery->getColumn(currentColumnIndex).isNull() or getUserByTokenQuery->getColumn(currentColumnIndex + 1).isNull()) {
                user.telemetry.data.push_back({.name = prop.name});
            } else {
                user.telemetry.data.push_back({getUserByTokenQuery->getColumn(currentColumnIndex).getInt64(), getUserByTokenQuery->getColumn(currentColumnIndex + 1).getInt64(), prop.name, prop.type});
            }
            currentColumnIndex += 2; // value & TS are stored so increment by 2
        }
    } catch (const std::exception &e) {
        RM_LOG(RM_LOG_LEVEL_PREFIX_ERROR, RM_LOG_AUTO_PREFIX, fmt::format("Failed to get user with token {}: caught SQLIte exception: {}", user.token.str(), e.what()));
        responseCode = RM_HTTP_CODE_INTERNAL_ERROR;
    }

    getUserByTokenQuery->tryReset();

    RM_LOG_DEBUG(RM_LOG_LEVEL_PREFIX_DEBUG, RM_LOG_AUTO_PREFIX, fmt::format("Call done in {}ns; token = {}", endElapsedTimer(), user.token.str()));

    return responseCode;
}

int UserDatabase::getUserIDByToken(User &user) {
#ifdef RM_DEBUG
    beginElapsedTimer();
#endif

    int64_t tokenX, tokenY;
    unpackUUID(user.token, tokenX, tokenY);

    int responseCode = RM_HTTP_CODE_OK;

    try {
        getUserIDByTokenQuery->bind(1, tokenX);
        getUserIDByTokenQuery->bind(2, tokenY);
        getUserIDByTokenQuery->executeStep();

        user.id = UUIDv4::UUID(getUserIDByTokenQuery->getColumn(0).getInt64(), getUserIDByTokenQuery->getColumn(1).getInt64());
    } catch (const std::exception &e) {
        RM_LOG(RM_LOG_LEVEL_PREFIX_ERROR, RM_LOG_AUTO_PREFIX, fmt::format("Failed to get user with token {}: caught SQLIte exception: {}", user.token.str(), e.what()));
        responseCode = RM_HTTP_CODE_INTERNAL_ERROR;
    }

    getUserIDByTokenQuery->tryReset();

    RM_LOG_DEBUG(RM_LOG_LEVEL_PREFIX_DEBUG, RM_LOG_AUTO_PREFIX, fmt::format("Call done in {}ns; token = {}", endElapsedTimer(), user.token.str()));

    return responseCode;
}

int UserDatabase::removeUserByToken(const UUIDv4::UUID &token) {
#ifdef RM_DEBUG
    beginElapsedTimer();
#endif

    int64_t tokenX, tokenY;
    unpackUUID(token, tokenX, tokenY);

    int responseCode = RM_HTTP_CODE_OK;

    try {
        removeUserByTokenQuery->bind(1, tokenX);
        removeUserByTokenQuery->bind(2, tokenY);
        removeUserByTokenQuery->exec();
    } catch (const std::exception &e) {
        RM_LOG(RM_LOG_LEVEL_PREFIX_ERROR, RM_LOG_AUTO_PREFIX, fmt::format("Failed to retire user with token {}: caught SQLIte exception: {}", token.str(), e.what()));
        responseCode = RM_HTTP_CODE_INTERNAL_ERROR;
    }

    removeUserByTokenQuery->tryReset();

    RM_LOG_DEBUG(RM_LOG_LEVEL_PREFIX_DEBUG, RM_LOG_AUTO_PREFIX, fmt::format("Call done in {}ns; token = {}", endElapsedTimer(), token.str()));

    return responseCode;
}

int UserDatabase::updateProfile(const User &user) {
#ifdef RM_DEBUG
    beginElapsedTimer();
#endif

    if (user.profile.data.empty()) {
        return RM_HTTP_CODE_OK;
    }

    int responseCode = RM_HTTP_CODE_OK;

    if ((responseCode = validateUser(user.token)) != RM_HTTP_CODE_OK) {
        RM_LOG(RM_LOG_LEVEL_PREFIX_ERROR, RM_LOG_AUTO_PREFIX, fmt::format("User profile update failed with invalid token {}", user.token.str()));
        return responseCode;
    }

    int64_t tokenX, tokenY;
    unpackUUID(user.token, tokenX, tokenY);

    // SQL injection countermeasure: no direct value insertion, we'll first precompile the query and bind them later

    std::stringstream stream;
    stream << "UPDATE users SET ";
    for (const auto &prop: user.profile.data) {
        if (not prop.isNull()) {
            stream << prop.name << " = ?, ";
        }
    }
    stream.seekp(-2, std::stringstream::cur); // goofy ahh last comma workaround: electric boogaloo reborn
    stream << " WHERE tokenX = " << tokenX << " and tokenY = " << tokenY;
    std::string query = stream.str();

    RM_LOG_DEBUG(RM_LOG_LEVEL_PREFIX_DEBUG, RM_LOG_AUTO_PREFIX, fmt::format("Update profile query: {}", query));

    try {
        SQLite::Statement statement(*db, query.c_str());

        for (int propIndex = 0; propIndex < user.profile.data.size(); propIndex++) {
            if (not user.profile.data[propIndex].isNull()) {
                statement.bind(propIndex + 1, user.profile.data[propIndex].value);
            }
        }

        statement.exec();
    } catch (const std::exception &e) {
        RM_LOG(RM_LOG_LEVEL_PREFIX_ERROR, RM_LOG_AUTO_PREFIX, fmt::format("Failed to update profile: caught SQLIte exception: {}", e.what()));
        responseCode = RM_HTTP_CODE_INTERNAL_ERROR;
    }

    RM_LOG_DEBUG(RM_LOG_LEVEL_PREFIX_DEBUG, RM_LOG_AUTO_PREFIX, fmt::format("Call done in {}ns, token = {}", endElapsedTimer(), user.token.str()));

    return responseCode;
}

int UserDatabase::updateTelemetry(const User &user) {
#ifdef RM_DEBUG
    beginElapsedTimer();
#endif

    if (user.telemetry.data.empty()) {
        return RM_HTTP_CODE_OK;
    }

    int responseCode = RM_HTTP_CODE_OK;

    if ((responseCode = validateUser(user.token)) != RM_HTTP_CODE_OK) {
        RM_LOG(RM_LOG_LEVEL_PREFIX_ERROR, RM_LOG_AUTO_PREFIX, fmt::format("User telemetry update failed with invalid token {}", user.token.str()));
        return responseCode;
    }

    int64_t tokenX, tokenY;
    unpackUUID(user.token, tokenX, tokenY);

    // SQL injection countermeasure is not needed there (well, probably) since a string-typed telemetry property is not allowed

    std::stringstream stream;
    stream << "UPDATE users SET ";
    for (const auto &prop: user.telemetry.data) {
        if (not prop.isNull()) {
            stream << prop.name << " = " << prop.value << ", " << prop.name << "TS = " << prop.timestamp << ", ";
        }
    }
    stream.seekp(-2, std::stringstream::cur); // goofy ahh last comma workaround: electric boogaloo reborn platinum edition
    stream << " WHERE tokenX = " << tokenX << " and tokenY = " << tokenY;
    std::string query = stream.str();

    RM_LOG_DEBUG(RM_LOG_LEVEL_PREFIX_DEBUG, RM_LOG_AUTO_PREFIX, fmt::format("Update telemetry query: {}", query));

    try {
        db->exec(query);
    } catch (const std::exception &e) {
        RM_LOG(RM_LOG_LEVEL_PREFIX_ERROR, RM_LOG_AUTO_PREFIX, fmt::format("Failed to update telemetry: caught SQLIte exception: {}", e.what()));
        responseCode = RM_HTTP_CODE_INTERNAL_ERROR;
    }

    RM_LOG_DEBUG(RM_LOG_LEVEL_PREFIX_DEBUG, RM_LOG_AUTO_PREFIX, fmt::format("Call done in {}ns, token = {}", endElapsedTimer(), user.token.str()));

    return responseCode;
}
