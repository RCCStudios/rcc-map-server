#pragma once

#include "../common.h"

#include "../data/UserDatabase.h"
#include "../data/AvatarManager.h"
#include "../web/WebServer.h"
#include "Config.h"
#include "Job.h"

#include <httplib.h>
#include <nlohmann/json.hpp>

#include <ctime>
#include <string>
#include <queue>
#include <functional>
#include <thread>
#include <condition_variable>
#include <atomic>
#include <csignal>

class Server {
    friend class UserDatabase;
    friend class AvatarManager;
    friend class WebServer;

    RM_DECLARE_SINGLETON(Server)

private:
    UserDatabase *userDatabase = nullptr;
    AvatarManager *avatarManager = nullptr;
    WebServer *webServer = nullptr;

    void signalHandlerThreadLoop();
    void inputThreadLoop();
    void workerThreadLoop();
    void webServerThreadLoop();

    void processInput();

    void executeJobAsync(const std::function<int()>& job);
    int executeJob(const std::function<int()>& job);

    // load jobs

    int loadConfig();
    int loadDatabases();
    int loadWebServer();

    // stop threads

    int stopSignalHandlerThread();
    int stopWorkerThread();
    int stopInputThread();
    int stopWebServerThread();

    // unload jobs

    int unloadDatabases();
    int unloadWebServer();

    // main jobs

    int sendTelemetryUpdate(User &user);
    int scheduleNextDump();
    int dumpTelemetry();

    std::mutex mainMutex;
    std::condition_variable mainCV;

    std::mutex workerMutex;
    std::condition_variable workerCV;
    std::thread workerThread;

    std::thread signalHandlerThread;
    std::thread inputThread;
    std::thread webServerThread;

    std::queue<Job> jobsToDo;

    std::string inputString;
    std::vector<std::string> inputArgs;

    std::atomic<std::time_t> nextDump = 0;

    Config config{};

    std::atomic_int code = 0;

public:
    void terminate(int signal = 0);
    int run();

    static std::atomic_bool running;
    static std::atomic_bool restartRequired;
};
