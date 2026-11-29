#pragma once

#include <string>

std::string port_graphics_config_path(const char* guest_path, const std::string& decoded_path,
                                      bool full_hd, bool sixty_fps);
