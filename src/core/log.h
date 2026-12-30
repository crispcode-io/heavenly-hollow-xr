#pragma once
#include <chrono>

#if defined(__ANDROID__)
#include <android/log.h>
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, "Sandbox", __VA_ARGS__)
#define LOGW(...) __android_log_print(ANDROID_LOG_WARN, "Sandbox", __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, "Sandbox", __VA_ARGS__)
#else
#include <cstdio>
#define LOGI(...) do { std::printf("[I] " __VA_ARGS__); std::printf("\n"); std::fflush(stdout); } while (0)
#define LOGW(...) do { std::printf("[W] " __VA_ARGS__); std::printf("\n"); std::fflush(stdout); } while (0)
#define LOGE(...) do { std::printf("[E] " __VA_ARGS__); std::printf("\n"); std::fflush(stdout); } while (0)
#endif

inline double nowSeconds() {
    using namespace std::chrono;
    return duration<double>(steady_clock::now().time_since_epoch()).count();
}
