#pragma once

#include <string>

struct ProfileProperty {
    std::string value;
    std::string name;

    [[nodiscard]] inline bool isNull() const {
        return value.empty();
    };
};
