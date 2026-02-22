/**
 * @file pch.h
 * @brief Precompiled header for the Orpheus Audio Engine.
 *
 * This header contains commonly used standard library and third-party
 * includes that are precompiled to improve build times.
 */
#pragma once

// STL Headers
#include <algorithm>
#include <chrono>
#include <cstddef>
#include <fstream>
#include <functional>
#include <iomanip>
#include <iostream>
#include <memory>
#ifndef __EMSCRIPTEN__
// std::thread and std::mutex require -sPTHREAD on Emscripten, which we don't
// enable at the library level. Guards removed if threading is added later.
#include <mutex>
#include <thread>
#endif
#include <string>
#include <unordered_map>
#include <vector>

// SoLoud headers
#include <soloud.h>
#include <soloud_biquadresonantfilter.h>
#include <soloud_bus.h>
#include <soloud_filter.h>
#include <soloud_freeverbfilter.h>
#include <soloud_wav.h>
#include <soloud_wavstream.h>

// JSON parsing
#include <nlohmann/json.hpp>
