#pragma once

// 发布版本和文件类型分别校验，避免与同号的早期构建共用数据。
#define WAVETRACE_VERSION "1.0.0"
#define WAVETRACE_FILE_VERSION 1, 0, 0, 0

#ifdef __cplusplus
namespace WaveTraceRelease {
inline constexpr char version[] = WAVETRACE_VERSION;
inline constexpr char applicationId[] = "WaveTrace-Desktop-" WAVETRACE_VERSION;
inline constexpr char projectFormat[] = "WaveTrace/WTP";
inline constexpr char recordingFormat[] = "WaveTrace/WTR/" WAVETRACE_VERSION;
} // namespace WaveTraceRelease
#endif
