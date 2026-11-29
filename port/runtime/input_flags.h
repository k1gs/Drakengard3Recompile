#pragma once

#include <string.h>

/* A Windows child can inherit an empty value for a disabled input option. */
static inline int port_input_flag_enabled(const char* value)
{
    return value && *value && strcmp(value, "0") != 0;
}
