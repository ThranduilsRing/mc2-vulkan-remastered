#pragma once
#include <stddef.h>
#include <string_view>

// Normal-runtime capture; no disk reads or hashing inside the exception filter. The string arguments must not be null.
void crashbundle_content_fd(int fd, std::string_view logical, std::string_view owner);
void crashbundle_content_image(std::string_view logical, const void* bytes, size_t size);
void crashbundle_mod(std::string_view id, int priority);
void crashbundle_save_point(std::string_view operation, std::string_view path);
extern "C" void crashbundle_device_lost(void);
// Last Vulkan state, flushed to debug_state/session_<pid>.vk on each change so an unclean exit names it at the next launch.
// key: "present" (last non-success present/acquire result), "alloc" (last allocation failure), "device" (device-lost flag).
// "battle_file": the open battle recording, "replays/battle-<k>.mc2replay" below the user folder; "" clears it. A crash report copies that file.
void crashbundle_note_vk(std::string_view key, std::string_view value);
// The PC of this session for crash.txt; key: "windows", "card" (name and driver), "mods". Also kept beside the session record for an unclean exit.
void crashbundle_note_system(std::string_view key, std::string_view value);
