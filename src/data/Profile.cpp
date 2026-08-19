#include "Profile.h"

std::vector<ProfileProperty> Profile::schema = {
    {.name = "username"},
    {.name = "telegram"},
    // avatar handling is AvatarManager's responsibility, not UserDatabase's, so it is not in there
};
