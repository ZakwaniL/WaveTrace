#pragma once

// 发布版本和文件类型分别校验，避免与同号的早期构建共用数据。
#define WAVETRACE_VERSION "2.0.0"
#define WAVETRACE_FILE_VERSION 2, 0, 0, 0

#ifdef __cplusplus
namespace WaveTraceRelease {
inline constexpr char version[] = WAVETRACE_VERSION;
// 2.0 使用独立的工作区、配置和录制格式，不迁移上一代数据。
inline constexpr char applicationId[] = "WaveTrace-Desktop-2.0.0";
inline constexpr char projectFormat[] = "WaveTrace/WTP/2";
inline constexpr char recordingFormat[] = "WaveTrace/WTR/2";
inline constexpr char indexFormat[] = "WaveTrace/WTI/2";
} // namespace WaveTraceRelease
#endif
