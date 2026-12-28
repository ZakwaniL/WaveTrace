#pragma once

// 发布版本和文件类型分别校验，避免与同号的早期构建共用数据。
#define WAVETRACE_VERSION "1.1.1"
#define WAVETRACE_FILE_VERSION 1, 1, 1, 0

#ifdef __cplusplus
namespace WaveTraceRelease {
inline constexpr char version[] = WAVETRACE_VERSION;
// 补丁升级沿用现有设置和数据格式，避免更换软件版本号时重置工作区。
inline constexpr char applicationId[] = "WaveTrace-Desktop-1.1.0";
inline constexpr char projectFormat[] = "WaveTrace/WTP";
inline constexpr char projectBaseVersion[] = "1.1.0";
inline constexpr char recordingFormat[] = "WaveTrace/WTR/1.1.0";
} // namespace WaveTraceRelease
#endif
