#pragma once

// Windows 文件属性、应用标识和文件格式共用发布版本。
#define WAVETRACE_VERSION "1.1.1"
#define WAVETRACE_FILE_VERSION 1, 1, 1, 0

#ifdef __cplusplus
namespace WaveTraceRelease {
inline constexpr char version[] = WAVETRACE_VERSION;
inline constexpr char applicationId[] = "WaveTrace-" WAVETRACE_VERSION;
inline constexpr char recordingFormat[] = "WaveTrace-" WAVETRACE_VERSION;
} // namespace WaveTraceRelease
#endif
