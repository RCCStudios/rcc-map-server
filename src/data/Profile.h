#pragma once

#include "ProfileProperty.h"
#include <vector>

struct Profile {
    std::vector<ProfileProperty> data;
    static std::vector<ProfileProperty> schema;
};
