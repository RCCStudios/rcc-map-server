#pragma once

#include <functional>
#include <future>

struct Job {
    std::function<int()> fun;
    std::shared_ptr<std::promise<int>> returnCode = nullptr;
};

