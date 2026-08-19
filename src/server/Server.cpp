#include "Server.h"

#include "../common.h"

#include "../data/User.h"

#include <yaml-cpp/yaml.h>

#include <iostream>
#include <fstream>
#include <chrono>
#include <filesystem>
#include <future>

std::unique_ptr<Server> Server::singletonInstance = nullptr;
bool Server::isInitialized = false;

std::atomic_bool Server::running = false;
std::atomic_bool Server::restartRequired = false;

int Server::init() {
    if (isInitialized) {
        RM_LOG(RM_LOG_LEVEL_PREFIX_ERROR, RM_LOG_AUTO_PREFIX, "Cannot initialize a Server object since it is already initialized");
        return RM_ERROR_CODE_ALREADY_INITIALIZED;
    }

    running = true;
    restartRequired = false;
    isInitialized = true;

    RM_LOG(RM_LOG_LEVEL_PREFIX_INFO, RM_LOG_AUTO_PREFIX, "Doing initial jobs");

    nextDump = time(nullptr);

    // do some initial jobs
    if ((code = loadConfig())) {
        return code;
    }
    if ((code = loadDatabases())) {
        return code;
    }
    if ((code = loadWebServer())) {
        return code;
    }
    if ((code = scheduleNextDump())) {
        return code;
    }

    RM_LOG(RM_LOG_LEVEL_PREFIX_INFO, RM_LOG_AUTO_PREFIX, "Initial jobs done");

    RM_LOG(RM_LOG_LEVEL_PREFIX_INFO, RM_LOG_AUTO_PREFIX, "Preparing for signal handling");
    sigset_t waitSet;
    sigemptyset(&waitSet);
    for (const int &signal: std::vector<int>({RM_HANDLEABLE_SIGNALS})) {
        sigaddset(&waitSet, signal);
    }
    pthread_sigmask(SIG_BLOCK, &waitSet, nullptr);

    RM_LOG(RM_LOG_LEVEL_PREFIX_INFO, RM_LOG_AUTO_PREFIX, "Initializing threads");

    signalHandlerThread = std::thread(&Server::signalHandlerThreadLoop, this);
    std::stringstream signalHandlerThreadIdStringStream;
    signalHandlerThreadIdStringStream << signalHandlerThread.get_id();
    RM_LOG(RM_LOG_LEVEL_PREFIX_INFO, RM_LOG_AUTO_PREFIX, fmt::format("Signal handler thread: {}", signalHandlerThreadIdStringStream.str()));

    workerThread = std::thread(&Server::workerThreadLoop, this);
    std::stringstream workerThreadIdStringStream;
    workerThreadIdStringStream << workerThread.get_id();
    RM_LOG(RM_LOG_LEVEL_PREFIX_INFO, RM_LOG_AUTO_PREFIX, fmt::format("Worker thread: {}", workerThreadIdStringStream.str()));

    inputThread = std::thread(&Server::inputThreadLoop, this);
    std::stringstream inputThreadIdStringStream;
    inputThreadIdStringStream << inputThread.get_id();
    RM_LOG(RM_LOG_LEVEL_PREFIX_INFO, RM_LOG_AUTO_PREFIX, fmt::format("Input thread: {}", inputThreadIdStringStream.str()));

    webServerThread = std::thread(&Server::webServerThreadLoop, this);
    std::stringstream webServerThreadIdStringStream;
    webServerThreadIdStringStream << webServerThread.get_id();
    RM_LOG(RM_LOG_LEVEL_PREFIX_INFO, RM_LOG_AUTO_PREFIX, fmt::format("Web server thread: {}", webServerThreadIdStringStream.str()));

    RM_LOG(RM_LOG_LEVEL_PREFIX_INFO, RM_LOG_AUTO_PREFIX, "Threads initialized");

    return 0;
}

int Server::destroy() {
    if (not isInitialized) {
        RM_LOG(RM_LOG_LEVEL_PREFIX_ERROR, RM_LOG_AUTO_PREFIX, "Cannot destroy a Server object since it is not initialized");
        return RM_ERROR_CODE_NOT_INITIALIZED;
    }

    RM_LOG(RM_LOG_LEVEL_PREFIX_INFO, RM_LOG_AUTO_PREFIX, "Stopping threads");

    stopWebServerThread();
    stopInputThread();
    stopWorkerThread();
    stopSignalHandlerThread();

    RM_LOG(RM_LOG_LEVEL_PREFIX_INFO, RM_LOG_AUTO_PREFIX, "Threads stopped");
    RM_LOG(RM_LOG_LEVEL_PREFIX_INFO, RM_LOG_AUTO_PREFIX, "Doing final jobs");

    unloadWebServer();
    unloadDatabases();

    RM_LOG(RM_LOG_LEVEL_PREFIX_INFO, RM_LOG_AUTO_PREFIX, "Final jobs done");

    isInitialized = false;
    return 0;
}

void Server::terminate(int signal) {
    if (signal) {
        RM_LOG(RM_LOG_LEVEL_PREFIX_INFO, RM_LOG_AUTO_PREFIX, fmt::format("Got termination call by signal {}", signal));
    } else {
        RM_LOG(RM_LOG_LEVEL_PREFIX_INFO, RM_LOG_AUTO_PREFIX, "Got termination call");
    }
    running = false;
    mainCV.notify_all(); // notify main thread of stopping execution
}

int Server::run() {
    // main app cycle
    while (running) {
        std::unique_lock<std::mutex> uniqueLocker(mainMutex);
        mainCV.wait_until(uniqueLocker, std::chrono::system_clock::from_time_t(nextDump), [] { return not running; });

        if (std::time(nullptr) >= nextDump - 1) {
            executeJob([this] { return dumpTelemetry(); });
            scheduleNextDump();
        }
    }

    return code;
}

void Server::signalHandlerThreadLoop() {
    sigset_t waitSet;
    sigemptyset(&waitSet);
    for (const int &signal: std::vector<int>({RM_HANDLEABLE_SIGNALS})) {
        sigaddset(&waitSet, signal);
    }

    timespec timeout{.tv_sec = 0, .tv_nsec = 200'000'000};

    while (running) {
        int sig = sigtimedwait(&waitSet, nullptr, &timeout);
        if (sig > 0) {
            terminate(sig);
        }
    }
}

void Server::workerThreadLoop() {
    while (running) {
        std::unique_lock<std::mutex> uniqueLocker(workerMutex);
        workerCV.wait(uniqueLocker, [this] { return not jobsToDo.empty() or not running; });

        if (not running) {
            if (not jobsToDo.empty()) {
                RM_LOG(RM_LOG_LEVEL_PREFIX_WARN, RM_LOG_AUTO_PREFIX, fmt::format("Going to drop a total of {} jobs", jobsToDo.size()));
                while (not jobsToDo.empty()) {
                    Job currentJob = jobsToDo.front();
                    jobsToDo.pop();
                    if (currentJob.returnCode != nullptr) {
                        currentJob.returnCode->set_value(RM_HTTP_CODE_SERVICE_UNAVAILABLE);
                    }
                }
            }
            break;
        }

        Job currentJob = jobsToDo.front();
        jobsToDo.pop();
        uniqueLocker.unlock();

        int returnCode = 0;

        try {
            returnCode = currentJob.fun();
        } catch (std::exception &e) {
            RM_LOG(RM_LOG_LEVEL_PREFIX_ERROR, RM_LOG_AUTO_PREFIX, fmt::format("Worker thread encountered an unhandled exception. Program execution will be terminated: {}", e.what()));
            code = RM_ERROR_CODE_UNKNOWN;
            terminate();
        }
        if (returnCode > RM_ERROR_CODE_THRESHOLD) {
            RM_LOG(RM_LOG_LEVEL_PREFIX_ERROR, RM_LOG_AUTO_PREFIX, fmt::format("Worker thread finished job execution with unsatisfactory code {}. See above for the errors. Program execution will be terminated", static_cast<int>(returnCode)));
            code = returnCode;
            terminate();
        }

        if (currentJob.returnCode != nullptr) {
            currentJob.returnCode->set_value(returnCode);
        }
    }
}

void Server::inputThreadLoop() {
    pollfd fds[1];
    fds[0].fd = STDIN_FILENO;
    fds[0].events = POLLIN;
    fds[0].revents = 0;

    while (running) {
        const int ret = poll(fds, 1, 200);

        if (ret < 0) {
            if (errno == EINTR) {
                continue;
            }
            RM_LOG(RM_LOG_LEVEL_PREFIX_ERROR, RM_LOG_AUTO_PREFIX, "Input poll failed");
            continue;
        }

        if (ret == 0) {
            continue;
        }

        std::getline(std::cin, inputString);
        processInput();
    }
}

void Server::webServerThreadLoop() {
    webServer->listen();
}

void Server::executeJobAsync(const std::function<int()> &job) {
    if (not running) {
        RM_LOG(RM_LOG_LEVEL_PREFIX_ERROR, RM_LOG_AUTO_PREFIX, "Failed to execute a job: the server object is not initialized");
        return;
    }

    std::unique_lock<std::mutex> uniqueLocker(workerMutex);
    jobsToDo.emplace(job);
    workerCV.notify_all();
}

int Server::executeJob(const std::function<int()> &job) {
    if (not running) {
        RM_LOG(RM_LOG_LEVEL_PREFIX_ERROR, RM_LOG_AUTO_PREFIX, "Failed to execute a job: worker thread is not running");
        return RM_HTTP_CODE_SERVICE_UNAVAILABLE;
    }

    std::shared_ptr<std::promise<int> > promise = std::make_shared<std::promise<int> >();
    std::future<int> future = promise->get_future();

    std::unique_lock<std::mutex> uniqueLocker(workerMutex);
    jobsToDo.emplace(job, std::move(promise));
    workerCV.notify_all();
    uniqueLocker.unlock();

    return future.get();
}

void Server::processInput() {
    inputArgs = splitString(inputString, ' ');

    if (inputArgs[0].empty()) {
        return;
    }

    if (inputArgs[0] == "stop") {
        terminate();
        return;
    }

    if (inputArgs[0] == "restart") {
        restartRequired = true;
        terminate();
        return;
    }

    if (inputArgs[0] == "hi") {
        RM_LOG(RM_LOG_LEVEL_PREFIX_INFO, RM_LOG_AUTO_PREFIX, "Hello!");
        return;
    }

    if (inputArgs[0] == "user") {
        if (inputArgs.size() == 1) {
            RM_LOG(RM_LOG_LEVEL_PREFIX_ERROR, RM_LOG_AUTO_PREFIX, fmt::format("Failed to parse command \"{}\": no subcommand found", inputString));
            return;
        }

        if (inputArgs[1] == "new") {
            OTP otp = 0;
            if (executeJob([this, &otp] { return userDatabase->beginUserRegistration(otp); }) != RM_HTTP_CODE_OK) {
                RM_LOG(RM_LOG_LEVEL_PREFIX_WARN, RM_LOG_AUTO_PREFIX, "Command execution failed");
            }
            std::string strOtp;
            intToHexString(otp, strOtp);
            RM_LOG(RM_LOG_LEVEL_PREFIX_INFO, RM_LOG_AUTO_PREFIX, fmt::format("New OTP for user registration created: {}. Enter it in app till {} to finish registration", strOtp, unixtimeToIso8601(time(nullptr) + config.otpRegistrationTimeToLive)));
            return;
        }

        if (inputArgs[1] == "remove") {
            if (inputArgs.size() == 2) {
                RM_LOG(RM_LOG_LEVEL_PREFIX_ERROR, RM_LOG_AUTO_PREFIX, fmt::format("Failed to parse command \"{}\": no argument found", inputString));
                return;
            }
            if (not checkStringForValidUUID(inputArgs[2])) {
                RM_LOG(RM_LOG_LEVEL_PREFIX_ERROR, RM_LOG_AUTO_PREFIX, fmt::format("Failed to parse command \"{}\": string to token conversion failed", inputString));
                return;
            }
            User user;
            user.token = UUIDv4::UUID::fromStrFactory(inputArgs[2]);

            if (executeJob([this, &user] { return userDatabase->getUserIDByToken(user); }) != RM_HTTP_CODE_OK) {
                RM_LOG(RM_LOG_LEVEL_PREFIX_WARN, RM_LOG_AUTO_PREFIX, "Command execution failed");
                return;
            }
            if (executeJob([this, &user] { return userDatabase->removeUserByToken(user.token); }) != RM_HTTP_CODE_OK) {
                RM_LOG(RM_LOG_LEVEL_PREFIX_WARN, RM_LOG_AUTO_PREFIX, "Command execution failed");
                return;
            }
            if (executeJob([this, &user] { return avatarManager->removeAvatarByUserID(user.id); }) != RM_HTTP_CODE_OK) {
                RM_LOG(RM_LOG_LEVEL_PREFIX_WARN, RM_LOG_AUTO_PREFIX, "Command execution failed");
                return;
            }
            return;
        }

        if (inputArgs[1] == "get") {
            std::vector<User> users;
            if (inputArgs.size() == 3) {
                for (std::string &strToken: splitString(inputArgs[2], ',')) {
                    if (not checkStringForValidUUID(strToken)) {
                        RM_LOG(RM_LOG_LEVEL_PREFIX_ERROR, RM_LOG_AUTO_PREFIX, fmt::format("Failed to parse command \"{}\": string to token conversion failed", inputString));
                        return;
                    }
                    User user{.token = UUIDv4::UUID::fromStrFactory(strToken)};
                    if (executeJob([this, &user] { return userDatabase->getUserByToken(user); }) != RM_HTTP_CODE_OK) {
                        RM_LOG(RM_LOG_LEVEL_PREFIX_WARN, RM_LOG_AUTO_PREFIX, "Command execution failed");
                        return;
                    }
                    users.push_back(user);
                }
            } else {
                if (executeJob([this, &users] { return userDatabase->getAllUsers(users); }) != RM_HTTP_CODE_OK) {
                    RM_LOG(RM_LOG_LEVEL_PREFIX_WARN, RM_LOG_AUTO_PREFIX, "Command execution failed");
                    return;
                }
            }
            if (users.empty()) {
                RM_LOG(RM_LOG_LEVEL_PREFIX_WARN, RM_LOG_AUTO_PREFIX, "No users found");
                return;
            }
            std::vector<std::vector<std::string> > tableContents;
            tableContents.push_back({"token", "id"});
            for (const auto &prop: Profile::schema) {
                tableContents[0].push_back(prop.name);
            }
            for (const auto &prop: Telemetry::schema) {
                tableContents[0].push_back(prop.name);
                tableContents[0].push_back(prop.name + "TS");
            }
            for (uint32_t userIndex = 0; userIndex < users.size(); userIndex++) {
                tableContents.emplace_back();
                tableContents[userIndex + 1].reserve(tableContents[0].size());
                tableContents[userIndex + 1].push_back(users[userIndex].token.str());
                tableContents[userIndex + 1].push_back(users[userIndex].id.str());
                for (const auto &prop: users[userIndex].profile.data) {
                    tableContents[userIndex + 1].push_back(prop.isNull() ? "-" : prop.value);
                }
                for (const auto &prop: users[userIndex].telemetry.data) {
                    if (prop.isNull()) {
                        tableContents[userIndex + 1].emplace_back("-");
                        tableContents[userIndex + 1].emplace_back("-");
                        continue;
                    }
                    switch (prop.type) {
                        case nlohmann::json::value_t::number_integer:
                            tableContents[userIndex + 1].push_back(std::to_string(std::bit_cast<int64_t>(prop.value)));
                            break;
                        case nlohmann::json::value_t::number_unsigned:
                            tableContents[userIndex + 1].push_back(std::to_string(std::bit_cast<uint64_t>(prop.value)));
                            break;
                        case nlohmann::json::value_t::number_float:
                            tableContents[userIndex + 1].push_back(std::to_string(std::bit_cast<double>(prop.value)));
                            break;
                        case nlohmann::json::value_t::boolean:
                            tableContents[userIndex + 1].push_back(std::to_string(static_cast<bool>(prop.value)));
                            break;
                        default:
                            RM_LOG(RM_LOG_LEVEL_PREFIX_WARN, RM_LOG_AUTO_PREFIX, fmt::format("Command execution failed: no conversion to string found for field \"{}\"", prop.name));
                            return;
                    }
                    tableContents[userIndex + 1].push_back(unixtimeToIso8601(prop.timestamp));
                }
            }
            printTable(tableContents);
            return;
        }

        RM_LOG(RM_LOG_LEVEL_PREFIX_ERROR, RM_LOG_AUTO_PREFIX, fmt::format("Failed to parse command \"{}\": unknown subcommand", inputString));
        return;
    }

    RM_LOG(RM_LOG_LEVEL_PREFIX_ERROR, RM_LOG_AUTO_PREFIX, fmt::format("Failed to parse command \"{}\": unknown command", inputString));
}

int Server::loadConfig() {
    RM_LOG(RM_LOG_LEVEL_PREFIX_INFO, RM_LOG_AUTO_PREFIX, "Loading config");

    YAML::Node YAMLConfig;

    if (not std::filesystem::exists(config.path)) {
        RM_LOG(RM_LOG_LEVEL_PREFIX_WARN, RM_LOG_AUTO_PREFIX, fmt::format("No config file found. A new one will be created at path \"{}\"", config.path));

        try {
            YAMLConfig["user_db_path"] = config.userDbPath;
            YAMLConfig["avatar_db_path"] = config.avatarDbPath;
            YAMLConfig["avatar_dir_path"] = config.avatarDirPath;

            YAMLConfig["server_cert_path"] = config.serverCertPath;
            YAMLConfig["server_private_key_path"] = config.serverPrivateKeyPath;
            YAMLConfig["server_listen_to_address"] = config.serverListenToAddress;
            YAMLConfig["server_listen_to_port"] = config.serverListenToPort;

            YAMLConfig["otp_web_server_pool_max_size"] = config.otpWebServerPoolMaxSize;
            YAMLConfig["otp_web_server_time_to_live"] = config.otpWebServerTimeToLive;
            YAMLConfig["otp_registration_pool_max_size"] = config.otpRegistrationPoolMaxSize;
            YAMLConfig["otp_registration_time_to_live"] = config.otpRegistrationTimeToLive;

            YAMLConfig["snapshot_interval"] = config.snapshotInterval;
            YAMLConfig["dump_interval"] = config.dumpInterval;

            std::filesystem::create_directories(std::filesystem::path(config.path).parent_path());

            std::ofstream configFile(config.path, std::ios::trunc);
            configFile << YAMLConfig;
            configFile.close();
        } catch (const std::exception &e) {
            RM_LOG(RM_LOG_LEVEL_PREFIX_ERROR, RM_LOG_AUTO_PREFIX, fmt::format("Failed to create config: {}", e.what()));
            return RM_ERROR_CODE_LIB_STD;
        }
    } else {
        try {
            YAMLConfig = YAML::LoadFile(config.path);

            config.userDbPath = YAMLConfig["user_db_path"].as<std::string>();
            config.avatarDbPath = YAMLConfig["avatar_db_path"].as<std::string>();
            config.avatarDirPath = YAMLConfig["avatar_dir_path"].as<std::string>();

            config.serverCertPath = YAMLConfig["server_cert_path"].as<std::string>();
            config.serverPrivateKeyPath = YAMLConfig["server_private_key_path"].as<std::string>();
            config.serverListenToAddress = YAMLConfig["server_listen_to_address"].as<std::string>();
            config.serverListenToPort = YAMLConfig["server_listen_to_port"].as<uint16_t>();

            config.otpWebServerPoolMaxSize = YAMLConfig["otp_web_server_pool_max_size"].as<uint32_t>();
            config.otpWebServerTimeToLive = YAMLConfig["otp_web_server_time_to_live"].as<uint32_t>();
            config.otpRegistrationPoolMaxSize = YAMLConfig["otp_registration_pool_max_size"].as<uint32_t>();
            config.otpRegistrationTimeToLive = YAMLConfig["otp_registration_time_to_live"].as<uint32_t>();

            config.snapshotInterval = YAMLConfig["snapshot_interval"].as<uint32_t>();
            config.dumpInterval = YAMLConfig["dump_interval"].as<uint32_t>();
        } catch (const std::exception &e) {
            RM_LOG(RM_LOG_LEVEL_PREFIX_ERROR, RM_LOG_AUTO_PREFIX, fmt::format("Failed to load config: {}", e.what()));
            return RM_ERROR_CODE_LIB_YAML;
        }
    }

    RM_LOG(RM_LOG_LEVEL_PREFIX_INFO, RM_LOG_AUTO_PREFIX, "Config loaded");

    return 0;
}

int Server::loadDatabases() {
    userDatabase = UserDatabase::getInstance();
    if ((code = userDatabase->init())) {
        RM_LOG(RM_LOG_LEVEL_PREFIX_FATAL, RM_LOG_AUTO_PREFIX, fmt::format("Failed to initialize a UserDatabase object (error code {}). See above for the errors", static_cast<int>(code)));
        return code;
    }

    avatarManager = AvatarManager::getInstance();
    if ((code = avatarManager->init())) {
        RM_LOG(RM_LOG_LEVEL_PREFIX_FATAL, RM_LOG_AUTO_PREFIX, fmt::format("Failed to initialize a AvatarManager object (error code {}). See above for the errors", static_cast<int>(code)));
        return code;
    }
    return 0;
}

int Server::loadWebServer() {
    webServer = WebServer::getInstance();
    if ((code = webServer->init())) {
        RM_LOG(RM_LOG_LEVEL_PREFIX_FATAL, RM_LOG_AUTO_PREFIX, fmt::format("Failed to initialize a WebServer object (error code {}). See above for the errors", static_cast<int>(code)));
        return code;
    }
    return 0;
}

int Server::stopSignalHandlerThread() {
    signalHandlerThread.join();
    RM_LOG(RM_LOG_LEVEL_PREFIX_INFO, RM_LOG_AUTO_PREFIX, "Signal handler thread joined");
    return 0;
}

int Server::stopWorkerThread() {
    workerCV.notify_all();
    workerThread.join();
    RM_LOG(RM_LOG_LEVEL_PREFIX_INFO, RM_LOG_AUTO_PREFIX, "Worker thread joined");
    return 0;
}

int Server::stopInputThread() {
    inputThread.join();
    RM_LOG(RM_LOG_LEVEL_PREFIX_INFO, RM_LOG_AUTO_PREFIX, "Input thread joined");
    return 0;
}

int Server::stopWebServerThread() {
    webServer->stopListening();
    webServerThread.join();
    RM_LOG(RM_LOG_LEVEL_PREFIX_INFO, RM_LOG_AUTO_PREFIX, "Web server thread joined");
    return 0;
}

int Server::unloadDatabases() {
    if ((code = userDatabase->destroy())) {
        RM_LOG(RM_LOG_LEVEL_PREFIX_ERROR, RM_LOG_AUTO_PREFIX, fmt::format("Failed to destroy a UserDatabase object (error code {}). See above for the errors", static_cast<int>(code)));
        return code;
    }
    UserDatabase::releaseInstance();

    if ((code = avatarManager->destroy())) {
        RM_LOG(RM_LOG_LEVEL_PREFIX_ERROR, RM_LOG_AUTO_PREFIX, fmt::format("Failed to destroy a AvatarManager object (error code {}). See above for the errors", static_cast<int>(code)));
        return code;
    }
    AvatarManager::releaseInstance();

    return 0;
}

int Server::unloadWebServer() {
    if ((code = webServer->destroy())) {
        RM_LOG(RM_LOG_LEVEL_PREFIX_ERROR, RM_LOG_AUTO_PREFIX, fmt::format("Failed to destroy a WebServer object (error code {}). See above for the errors", static_cast<int>(code)));
        return code;
    }

    WebServer::releaseInstance();
    return 0;
}

int Server::sendTelemetryUpdate(User &user) {
    if (not webServer->hasOpenWebsockets()) {
        return 0;
    }

    // since this DB call is inside a job it is OK to call it without worrying about thread safety
    if (int responseCode = 0; (responseCode = userDatabase->getUserIDByToken(user)) != RM_HTTP_CODE_OK) {
        RM_LOG(RM_LOG_LEVEL_PREFIX_ERROR, RM_LOG_AUTO_PREFIX, fmt::format("Telemetry update for WebSockets failed: database call finished with unsatisfactory code {}", responseCode));
        return responseCode;
    }

    nlohmann::json data({{"id", user.id.str()}});
    for (const TelemetryProperty &prop: user.telemetry.data) {
        switch (prop.type) {
            case nlohmann::json::value_t::number_integer:
                data[prop.name] = std::bit_cast<int64_t>(prop.value);
                break;
            case nlohmann::json::value_t::number_unsigned:
                data[prop.name] = std::bit_cast<uint64_t>(prop.value);
                break;
            case nlohmann::json::value_t::number_float:
                data[prop.name] = std::bit_cast<double>(prop.value);
                break;
            case nlohmann::json::value_t::boolean:
                data[prop.name] = static_cast<bool>(prop.value);
                break;
            default:
                data[prop.name] = nullptr;
        }
    }

    return webServer->sendToWebSockets(data.dump());
}

int Server::scheduleNextDump() {
    nextDump += config.dumpInterval;
    RM_LOG(RM_LOG_LEVEL_PREFIX_INFO, RM_LOG_AUTO_PREFIX, fmt::format("Next dump at {}", unixtimeToIso8601(nextDump)));

    return 0;
}

int Server::dumpTelemetry() {
    RM_LOG(RM_LOG_LEVEL_PREFIX_INFO, RM_LOG_AUTO_PREFIX, "NOT IMPLEMENTED");

    return 0;
}
