#include "WebServer.h"

#include <nlohmann/json.hpp>

#include "../data/User.h"
#include "../data/Avatar.h"

#include "../server/Server.h"
#include "../common.h"

std::unique_ptr<WebServer> WebServer::singletonInstance = nullptr;
bool WebServer::isInitialized = false;

int WebServer::init() {
    RM_LOG(RM_LOG_LEVEL_PREFIX_INFO, RM_LOG_AUTO_PREFIX, "Initializing WebServer object");

    if (isInitialized) {
        RM_LOG(RM_LOG_LEVEL_PREFIX_ERROR, RM_LOG_AUTO_PREFIX, "Cannot initialize a WebServer object since it is already initialized");
        return RM_ERROR_CODE_ALREADY_INITIALIZED;
    }

    isInitialized = true;
    parentServer = Server::getInstance();

    RM_LOG(RM_LOG_LEVEL_PREFIX_INFO, RM_LOG_AUTO_PREFIX, "Initializing OTP pool");

    otpPool = std::make_unique<OTPPool>(parentServer->config.otpWebServerPoolMaxSize, parentServer->config.otpWebServerTimeToLive);

    RM_LOG(RM_LOG_LEVEL_PREFIX_INFO, RM_LOG_AUTO_PREFIX, "OTP pool initialized");
    RM_LOG(RM_LOG_LEVEL_PREFIX_INFO, RM_LOG_AUTO_PREFIX, "Initializing HTTPlib WebServer");

    try {
#ifdef RM_SSL_SUPPORT
        if (not std::filesystem::exists(Server::getInstance()->config.serverCertPath)) {
            RM_LOG(RM_LOG_LEVEL_PREFIX_WARN, RM_LOG_AUTO_PREFIX, fmt::format("No certificate file found at path \"{}\"", Server::getInstance()->config.serverCertPath));
        }
        if (not std::filesystem::exists(Server::getInstance()->config.serverPrivateKeyPath)) {
            RM_LOG(RM_LOG_LEVEL_PREFIX_WARN, RM_LOG_AUTO_PREFIX, fmt::format("No private key file found at path \"{}\"", Server::getInstance()->config.serverPrivateKeyPath));
        }

        webServer = std::make_unique<httplib::SSLServer>(Server::getInstance()->config.serverCertPath.c_str(), Server::getInstance()->config.serverPrivateKeyPath.c_str());
#else
        webServer = std::make_unique<httplib::Server>();
#endif

        webServer->Post("/api/register", [this](const httplib::Request &request, httplib::Response &response) {
#ifdef RM_DEBUG
            beginElapsedTimer();
#endif

            User user{};
            OTP otp = 0;
            std::string strOtp;

            try {
                nlohmann::json data = nlohmann::json::parse(request.body);
                strOtp = data["otp"].get<std::string>();

                for (const auto &prop: user.profile.data) {
                    if (data[prop.name].is_null()) {
                        user.profile.data.push_back({.name = prop.name});
                    }
                    if (not data[prop.name].is_string()) {
                        throw std::runtime_error(std::string("Wrong type for ") + prop.name);
                    }
                    user.profile.data.push_back({data[prop.name].get<std::string>(), prop.name});
                }
            } catch (std::exception &e) {
                RM_LOG_DEBUG(RM_LOG_LEVEL_PREFIX_DEBUG, RM_LOG_AUTO_PREFIX, fmt::format("Request parsing failed: {}; body: {}", e.what(), request.body));
                response.status = static_cast<httplib::StatusCode>(RM_HTTP_CODE_BAD_REQUEST);
                return;
            }

            if (not hexStringToInt(strOtp, otp, 8)) {
                response.status = static_cast<httplib::StatusCode>(RM_HTTP_CODE_BAD_REQUEST);
                return;
            }

            if ((response.status = static_cast<httplib::StatusCode>(parentServer->executeJob([this, otp, &user] { return parentServer->userDatabase->finishUserRegistration(otp, user); }))) != RM_HTTP_CODE_OK) {
                return;
            }

            response.set_content(nlohmann::json({{"token", user.token.str()}}).dump(), "application/json");
            // not assigning result to response.status so token always gets sent with 200 OK and server avoids token loss if updateProfile fails
            parentServer->executeJob([this, &user] { return parentServer->userDatabase->updateProfile(user); });

            RM_LOG_DEBUG(RM_LOG_LEVEL_PREFIX_DEBUG, RM_LOG_AUTO_PREFIX, fmt::format("Request satisfied in {}ns; token = {}", endElapsedTimer(), user.token.str()));
        });

        webServer->Post("/api/user", [this](const httplib::Request &request, httplib::Response &response) {
#ifdef RM_DEBUG
            beginElapsedTimer();
#endif

            User user{};

            if ((response.status = static_cast<httplib::StatusCode>(parseAuthHeader(request.get_header_value("Authorization"), user.token))) != RM_HTTP_CODE_OK) {
                return;
            }

            std::string avatarString;

            try {
                nlohmann::json data = nlohmann::json::parse(request.body);

                for (const auto &prop: Profile::schema) {
                    if (data[prop.name].is_null()) {
                        user.profile.data.push_back({.name = prop.name});
                        continue;
                    }
                    if (not data[prop.name].is_string()) {
                        throw std::runtime_error(std::string("Wrong type for ") + prop.name);
                    }
                    user.profile.data.push_back({data[prop.name].get<std::string>(), prop.name});
                }

                if (data["avatar"].is_string()) {
                    avatarString = data["avatar"].get<std::string>();
                }
            } catch (std::exception &e) {
                RM_LOG_DEBUG(RM_LOG_LEVEL_PREFIX_DEBUG, RM_LOG_AUTO_PREFIX, fmt::format("Request parsing failed: {}; body: {}", e.what(), request.body));
                response.status = static_cast<httplib::StatusCode>(RM_HTTP_CODE_BAD_REQUEST);
                return;
            }

            if (not avatarString.empty()) {
                Avatar avatar;
                if (not base64StringToAsciiString(avatarString, avatar.data)) {
                    RM_LOG_DEBUG(RM_LOG_LEVEL_PREFIX_DEBUG, RM_LOG_AUTO_PREFIX, fmt::format("Request parsing failed: base64 to ASCII conversion failed \"{}\"", avatarString));
                    response.status = static_cast<httplib::StatusCode>(RM_HTTP_CODE_BAD_REQUEST);
                    return;
                }

                if ((response.status = static_cast<httplib::StatusCode>(parentServer->executeJob([this, &user] { return parentServer->userDatabase->getUserIDByToken(user); }))) != RM_HTTP_CODE_OK) {
                    return;
                }

                avatar.userID = user.id;

                if ((response.status = static_cast<httplib::StatusCode>(parentServer->executeJob([this, &avatar] { return parentServer->avatarManager->putAvatarByUserID(avatar); }))) != RM_HTTP_CODE_OK) {
                    return;
                }
            }

            if (user.profile.data.empty()) {
                return;
            }

            response.status = static_cast<httplib::StatusCode>(parentServer->executeJob([this, &user] { return parentServer->userDatabase->updateProfile(user); }));
            RM_LOG_DEBUG(RM_LOG_LEVEL_PREFIX_DEBUG, RM_LOG_AUTO_PREFIX, fmt::format("Request satisfied in {}ns; token = {}", endElapsedTimer(), user.token.str()));
        });

        webServer->Get("/api/user", [this](const httplib::Request &request, httplib::Response &response) {
#ifdef RM_DEBUG
            beginElapsedTimer();
#endif

            User user;
            if ((response.status = static_cast<httplib::StatusCode>(parseAuthHeader(request.get_header_value("Authorization"), user.token))) != RM_HTTP_CODE_OK) {
                return;
            }

            if ((response.status = static_cast<httplib::StatusCode>(parentServer->executeJob([this, &user] { return parentServer->userDatabase->getUserByToken(user); }))) != RM_HTTP_CODE_OK) {
                return;
            }

            nlohmann::json data;

            for (const auto &prop: user.profile.data) {
                if (prop.isNull()) {
                    data[prop.name] = nullptr;
                } else {
                    data[prop.name] = prop.value;
                }
            }
            if (Avatar avatar{.userID = user.id}; static_cast<httplib::StatusCode>(parentServer->executeJob([this, &avatar] { return parentServer->avatarManager->getAvatarIDByUserID(avatar); })) == RM_HTTP_CODE_OK) {
                data["avatarPath"] = "/api/avatar/" + avatar.avatarID.str();
            }
            else {
                data["avatarPath"] = nullptr;
            }

            response.set_content(data.dump(), "application/json");

            RM_LOG_DEBUG(RM_LOG_LEVEL_PREFIX_DEBUG, RM_LOG_AUTO_PREFIX, fmt::format("Request satisfied in {}ns; token = {}", endElapsedTimer(), user.token.str()));
        });

        webServer->Post("/api/telemetry", [this](const httplib::Request &request, httplib::Response &response) {
#ifdef RM_DEBUG
            beginElapsedTimer();
#endif

            User user;
            if ((response.status = static_cast<httplib::StatusCode>(parseAuthHeader(request.get_header_value("Authorization"), user.token))) != RM_HTTP_CODE_OK) {
                return;
            }

            try {
                const std::time_t now = time(nullptr);

                nlohmann::json data = nlohmann::json::parse(request.body);

                for (const auto &prop: Telemetry::schema) {
                    if (data[prop.name].is_null()) {
                        user.telemetry.data.push_back({.name = prop.name});
                        continue;
                    }
                    if (data[prop.name].type() != prop.type) {
                        throw std::runtime_error(std::string("Wrong type for ") + prop.name);
                    }
                    switch (prop.type) {
                        case nlohmann::json::value_t::number_integer:
                            user.telemetry.data.push_back({std::bit_cast<int64_t>(data[prop.name].get<int64_t>()), now, prop.name, prop.type});
                            break;
                        case nlohmann::json::value_t::number_unsigned:
                            user.telemetry.data.push_back({std::bit_cast<int64_t>(data[prop.name].get<uint64_t>()), now, prop.name, prop.type});
                            break;
                        case nlohmann::json::value_t::number_float:
                            user.telemetry.data.push_back({std::bit_cast<int64_t>(data[prop.name].get<double>()), now, prop.name, prop.type});
                            break;
                        case nlohmann::json::value_t::boolean:
                            user.telemetry.data.push_back({static_cast<int64_t>(data[prop.name].get<bool>()), now, prop.name, prop.type});
                            break;
                        default:
                            throw std::runtime_error(std::string("Unsupported type ") + data[prop.name].type_name());
                    }
                }
            } catch (std::exception &e) {
                RM_LOG_DEBUG(RM_LOG_LEVEL_PREFIX_DEBUG, RM_LOG_AUTO_PREFIX, fmt::format("Request parsing failed: {}; body: {}", e.what(), request.body));
                response.status = static_cast<httplib::StatusCode>(RM_HTTP_CODE_BAD_REQUEST);
                return;
            }

            if (user.telemetry.data.empty()) {
                return;
            }

            response.status = static_cast<httplib::StatusCode>(parentServer->executeJob([this, &user] { return parentServer->userDatabase->updateTelemetry(user); }));
            parentServer->executeJob([this, &user] { return parentServer->sendTelemetryUpdate(user); });

            RM_LOG_DEBUG(RM_LOG_LEVEL_PREFIX_DEBUG, RM_LOG_AUTO_PREFIX, fmt::format("Request satisfied in {}ns; token = {}", endElapsedTimer(), user.token.str()));
        });

        webServer->Get("/api/telemetry", [this](const httplib::Request &request, httplib::Response &response) {
#ifdef RM_DEBUG
            beginElapsedTimer();
#endif

            UUIDv4::UUID token;
            if ((response.status = static_cast<httplib::StatusCode>(parseAuthHeader(request.get_header_value("Authorization"), token))) != RM_HTTP_CODE_OK) {
                return;
            }

            if ((response.status = static_cast<httplib::StatusCode>(parentServer->executeJob([this, &token] { return parentServer->userDatabase->validateUser(token); }))) != RM_HTTP_CODE_OK) {
                return;
            }

            std::vector<User> users;
            if ((response.status = static_cast<httplib::StatusCode>(parentServer->executeJob([this, &users] { return parentServer->userDatabase->getAllUsers(users); }))) != RM_HTTP_CODE_OK) {
                return;
            }

            nlohmann::json data = nlohmann::json::array();

            for (const User &user: users) {
                nlohmann::json userData({
                    {"id", user.id.str()}
                });

                for (const auto &prop: user.profile.data) {
                    if (prop.isNull()) {
                        userData[prop.name] = nullptr;
                    } else {
                        userData[prop.name] = prop.value;
                    }
                }
                if (Avatar avatar{.userID = user.id}; static_cast<httplib::StatusCode>(parentServer->executeJob([this, &avatar] { return parentServer->avatarManager->getAvatarIDByUserID(avatar); })) == RM_HTTP_CODE_OK) {
                    userData["avatarPath"] = "/api/avatar/" + avatar.avatarID.str();
                }

                for (const auto &prop: user.telemetry.data) {
                    switch (prop.type) {
                        case nlohmann::json::value_t::number_integer:
                            userData[prop.name] = {{"value", std::bit_cast<int64_t>(prop.value)}, {"timestamp", prop.timestamp}};
                            break;
                        case nlohmann::json::value_t::number_unsigned:
                            userData[prop.name] = {{"value", std::bit_cast<uint64_t>(prop.value)}, {"timestamp", prop.timestamp}};
                            break;
                        case nlohmann::json::value_t::number_float:
                            userData[prop.name] = {{"value", std::bit_cast<double>(prop.value)}, {"timestamp", prop.timestamp}};
                            break;
                        case nlohmann::json::value_t::boolean:
                            userData[prop.name] = {{"value", static_cast<bool>(prop.value)}, {"timestamp", prop.timestamp}};
                            break;
                        default:
                            userData[prop.name] = nullptr;
                    }
                }

                data.push_back(userData);
            }

            response.set_content(data.dump(), "application/json");

            RM_LOG_DEBUG(RM_LOG_LEVEL_PREFIX_DEBUG, RM_LOG_AUTO_PREFIX, fmt::format("Request satisfied in {}ns; token = {}", endElapsedTimer(), token.str()));
        });

        webServer->Get("/api/otp", [this](const httplib::Request &request, httplib::Response &response) {
#ifdef RM_DEBUG
            beginElapsedTimer();
#endif

            UUIDv4::UUID token;
            if ((response.status = static_cast<httplib::StatusCode>(parseAuthHeader(request.get_header_value("Authorization"), token))) != RM_HTTP_CODE_OK) {
                return;
            }

            if ((response.status = static_cast<httplib::StatusCode>(parentServer->executeJob([this, &token] { return parentServer->userDatabase->validateUser(token); }))) != RM_HTTP_CODE_OK) {
                return;
            }

            OTP otp;
            if ((otp = otpPool->getOTP(token)) == 0) {
                response.status = RM_HTTP_CODE_TOO_MANY_REQUESTS;
                return;
            }
            std::string otpString;
            intToHexString(otp, otpString);
            response.set_content(nlohmann::json({{"otp", otpString}}).dump(), "application/json");

            RM_LOG_DEBUG(RM_LOG_LEVEL_PREFIX_DEBUG, RM_LOG_AUTO_PREFIX, fmt::format("Request satisfied in {}ns; token = {}", endElapsedTimer(), token.str()));
        });

        webServer->Get("/api/token", [this](const httplib::Request &request, httplib::Response &response) {
#ifdef RM_DEBUG
            beginElapsedTimer();
#endif

            OTP otp;
            UUIDv4::UUID token;

            try {
                if (request.get_header_value("Authorization").substr(0, 7) != "Bearer ") {
                    throw std::runtime_error(std::string("Invalid authorization header \"") + request.get_header_value("Authorization").substr(0, 7) + std::string("\""));
                }
                if (not hexStringToInt(request.get_header_value("Authorization").substr(7), otp, 8)) {
                    throw std::runtime_error(std::string("Invalid OTP \"") + request.get_header_value("Authorization").substr(7) + std::string("\""));
                }
                if ((token = otpPool->getToken(otp)) == UUIDv4::UUID(0, 0)) {
                    throw std::runtime_error(std::string("Incorrect OTP \"") + request.get_header_value("Authorization").substr(7) + std::string("\""));
                }
            } catch (std::exception &e) {
                RM_LOG_DEBUG(RM_LOG_LEVEL_PREFIX_DEBUG, RM_LOG_AUTO_PREFIX, fmt::format("Request auth failed: {}", e.what()));
                response.status = static_cast<httplib::StatusCode>(RM_HTTP_CODE_UNAUTHORIZED);
                return;
            }

            response.status = static_cast<httplib::StatusCode>(RM_HTTP_CODE_OK);
            response.set_content(nlohmann::json({{"token", token.str()}}).dump(), "application/json");

            RM_LOG_DEBUG(RM_LOG_LEVEL_PREFIX_DEBUG, RM_LOG_AUTO_PREFIX, fmt::format("Request satisfied in {}ns; token = {}", endElapsedTimer(), token.str()));
        });

        webServer->Get("/api/avatar/:id", [this](const httplib::Request &request, httplib::Response &response) {
#ifdef RM_DEBUG
            beginElapsedTimer();
#endif

            const std::string idString = request.path_params.at("id");
            if (not checkStringForValidUUID(idString)) {
                RM_LOG_DEBUG(RM_LOG_LEVEL_PREFIX_DEBUG, RM_LOG_AUTO_PREFIX, fmt::format("Request auth failed: string to id conversion failed \"{}\"", idString));
                response.status = static_cast<httplib::StatusCode>(RM_HTTP_CODE_BAD_REQUEST);
                return;
            }

            Avatar avatar{.avatarID = UUIDv4::UUID::fromStrFactory(idString)};
            if ((response.status = static_cast<httplib::StatusCode>(parentServer->executeJob([this, &avatar] { return parentServer->avatarManager->getAvatarByAvatarID(avatar); }))) == RM_HTTP_CODE_OK) {
                response.set_content(avatar.data, "image/jpeg");
            }

            RM_LOG_DEBUG(RM_LOG_LEVEL_PREFIX_DEBUG, RM_LOG_AUTO_PREFIX, fmt::format("Request satisfied in {}ns; id = {}", endElapsedTimer(), avatar.avatarID.str()));
        });

        webServer->WebSocket(
#ifdef RM_SSL_SUPPORT
            "/api/wss",
#else
            "/api/ws",
#endif
            [this](const httplib::Request &request, httplib::ws::WebSocket &webSocket) {
                UUIDv4::UUID token;
                if (int responseCode = 0; (responseCode = parseAuthHeader(request.get_header_value("Sec-WebSocket-Protocol"), token)) != RM_HTTP_CODE_OK) {
                    webSocket.close(httplib::ws::CloseStatus::PolicyViolation, fmt::format("Authorization failed: {}", responseCode));
                    return;
                }

                if (int responseCode = 0; (responseCode = parentServer->executeJob([this, &token] { return parentServer->userDatabase->validateUser(token); })) != RM_HTTP_CODE_OK) {
                    webSocket.close(httplib::ws::CloseStatus::PolicyViolation, fmt::format("Authorization failed: {}", responseCode));
                    return;
                }

                {
                    std::lock_guard<std::mutex> lock(openWebSocketsMutex);
                    openWebSockets.push_back(&webSocket);
                }
                RM_LOG_DEBUG(RM_LOG_LEVEL_PREFIX_DEBUG, RM_LOG_AUTO_PREFIX, fmt::format("WebSocket connection opened (pointer {})", static_cast<void *>(&webSocket)));

                std::string _;
                while (webSocket.is_open()) {
                    if (webSocket.read(_) == httplib::ws::ReadResult::Fail) {
                        break;
                    }
                }

                {
                    std::lock_guard<std::mutex> lock(openWebSocketsMutex);
                    openWebSockets.remove(&webSocket);
                }
                RM_LOG_DEBUG(RM_LOG_LEVEL_PREFIX_DEBUG, RM_LOG_AUTO_PREFIX, fmt::format("WebSocket connection closed (pointer {})", static_cast<void *>(&webSocket)));
            },
            [](const std::vector<std::string> &protocols) { return protocols[0]; });
    } catch (std::exception &e) {
        RM_LOG(RM_LOG_LEVEL_PREFIX_FATAL, RM_LOG_AUTO_PREFIX, fmt::format("Failed to load the web server: {}", e.what()));
        return RM_ERROR_CODE_LIB_HTTP;
    }

    RM_LOG(RM_LOG_LEVEL_PREFIX_INFO, RM_LOG_AUTO_PREFIX, "HTTPlib WebServer initialized");
    RM_LOG(RM_LOG_LEVEL_PREFIX_INFO, RM_LOG_AUTO_PREFIX, "WebServer object initialized");

    return 0;
}

int WebServer::destroy() {
    RM_LOG(RM_LOG_LEVEL_PREFIX_INFO, RM_LOG_AUTO_PREFIX, "Destroying WebServer object");

    if (not isInitialized) {
        RM_LOG(RM_LOG_LEVEL_PREFIX_ERROR, RM_LOG_AUTO_PREFIX, "Cannot destroy a WebServer object since it is not initialized");
        return RM_ERROR_CODE_NOT_INITIALIZED;
    }

    isInitialized = false;
    RM_LOG(RM_LOG_LEVEL_PREFIX_INFO, RM_LOG_AUTO_PREFIX, "WebServer object destroyed");

    return 0;
}

int WebServer::parseAuthHeader(const std::string &header, UUIDv4::UUID &token) {
    if (header.size() < 7 or not(header.substr(0, 7) == "Bearer " or header.substr(0, 7) == "bearer.")) {
        RM_LOG_DEBUG(RM_LOG_LEVEL_PREFIX_DEBUG, RM_LOG_AUTO_PREFIX, fmt::format("Request auth failed: invalid authorization header \"{}\"", header));
        return RM_HTTP_CODE_UNAUTHORIZED;
    }
    if (not checkStringForValidUUID(header.substr(7))) {
        RM_LOG_DEBUG(RM_LOG_LEVEL_PREFIX_DEBUG, RM_LOG_AUTO_PREFIX, fmt::format("Request auth failed: string to token conversion failed \"{}\"", header));
        return RM_HTTP_CODE_UNAUTHORIZED;
    }
    token = UUIDv4::UUID::fromStrFactory(header.substr(7));
    return RM_HTTP_CODE_OK;
}

bool WebServer::hasOpenWebsockets() {
    std::lock_guard<std::mutex> lock(openWebSocketsMutex);
    return not openWebSockets.empty();
}

int WebServer::listen() {
#ifdef RM_SSL_SUPPORT
    RM_LOG(RM_LOG_LEVEL_PREFIX_INFO, RM_LOG_AUTO_PREFIX, "Using HTTPS protocol");
#else
    RM_LOG(RM_LOG_LEVEL_PREFIX_INFO, RM_LOG_AUTO_PREFIX, "Using HTTP protocol");
#endif

    RM_LOG(RM_LOG_LEVEL_PREFIX_INFO, RM_LOG_AUTO_PREFIX, fmt::format("Listening on {}:{}", parentServer->config.serverListenToAddress, parentServer->config.serverListenToPort));
    webServer->listen(parentServer->config.serverListenToAddress, parentServer->config.serverListenToPort);

    return 0;
}

int WebServer::stopListening() {
    RM_LOG(RM_LOG_LEVEL_PREFIX_INFO, RM_LOG_AUTO_PREFIX, "Stopping web interactions");
    std::lock_guard<std::mutex> lock(openWebSocketsMutex);
    for (httplib::ws::WebSocket *const webSocket: openWebSockets) {
        webSocket->close(httplib::ws::CloseStatus::GoingAway, "Server is shutting down");
    }
    openWebSockets.clear();

    webServer->stop();

    RM_LOG(RM_LOG_LEVEL_PREFIX_INFO, RM_LOG_AUTO_PREFIX, "Web interactions stopped");
    return 0;
}

int WebServer::sendToWebSockets(const std::string &message) {
    std::lock_guard<std::mutex> lock(openWebSocketsMutex);
    for (httplib::ws::WebSocket *const webSocket: openWebSockets) {
        if (webSocket->is_open()) {
            webSocket->send(message);
        }
    }
    RM_LOG_DEBUG(RM_LOG_LEVEL_PREFIX_DEBUG, RM_LOG_AUTO_PREFIX, fmt::format("Sent message to {} websockets", openWebSockets.size()));
    return 0;
}
