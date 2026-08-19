#pragma once

#include "Telemetry.h"
#include "Profile.h"

#include <uuid_v4.h>

struct User {
    UUIDv4::UUID token;
    UUIDv4::UUID id;

    Profile profile{};
    Telemetry telemetry{};
};
