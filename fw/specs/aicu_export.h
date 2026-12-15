// specs/aicu_export.h — AICU-SS 符号可见性 / 导出宏
//
// 所有 specs/*.h 和实现文件都应 include 本头以获得 AIC_EXPORT 宏。
// - Linux / macOS：__attribute__((visibility("default")))
// - Windows MSVC 构建动态库：-DAIC_BUILD_DLL → __declspec(dllexport)
// - Windows 静态构建（exe / 静态库 / 裸机）：-DAIC_STATIC → 宏为空（不出不进）
// - Windows MSVC 作为消费者（未定义上述两者）：__declspec(dllimport)
//
// 实现者按构建形态三选一：
//   -DAIC_BUILD_DLL  构建 DLL（Makefile / CMakeLists.txt 已处理）
//   -DAIC_STATIC     静态可执行 / 静态库 / 嵌入式裸机（C10 新增，2026-10-18；
//                    修宪案：doc/AICU-SS-C10静态出口修宪案-2026-10-18.md）
//   （都不定义）     作为 DLL 消费者被 include
//
// 历史：C10 前 Windows 静态构建无正式出口，只能由构建层补 -DAIC_BUILD_DLL
// 让宏展开为 dllexport 绕过 dllimport 链接失败（语义错位补丁，四处构建
// 脚本）。该补丁现仍有效（AIC_BUILD_DLL 分支优先），但新构建应使用
// AIC_STATIC 获得语义正确的静态出口。

#ifndef AIC_EXPORT_H
#define AIC_EXPORT_H

#if defined(_WIN32)
#  ifdef AIC_BUILD_DLL
#    define AIC_EXPORT __declspec(dllexport)
#  elif defined(AIC_STATIC)
#    define AIC_EXPORT
#  else
#    define AIC_EXPORT __declspec(dllimport)
#  endif
#else
#  define AIC_EXPORT __attribute__((visibility("default")))
#endif

#endif // AIC_EXPORT_H
