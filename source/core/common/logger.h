// Copyright (C) <2018> Intel Corporation
//
// SPDX-License-Identifier: Apache-2.0

// Modernized C++20 spdlog-based logger replacing legacy log4cxx.

#ifndef ERIZO_SRC_ERIZO_LOGGER_H_
#define ERIZO_SRC_ERIZO_LOGGER_H_

#include <array>
#include <cstdarg>
#include <cstdio>
#include <memory>
#include <string>
#include <string_view>

#include <spdlog/sinks/stdout_color_sinks.h>
#include <spdlog/spdlog.h>

namespace framedag_common {

[[nodiscard]] inline std::shared_ptr<spdlog::logger> getOrCreateLogger(std::string_view name)
{
    const std::string key(name);
    if (auto existing = spdlog::get(key)) {
        return existing;
    }
    try {
        return spdlog::stdout_color_mt(key);
    } catch (const spdlog::spdlog_ex&) {
        if (auto existing = spdlog::get(key)) {
            return existing;
        }
        return spdlog::default_logger();
    }
}

// Formats printf-style messages using a small stack buffer (512B) with heap fallback
// so media threads avoid large stack allocations and never silently truncate long logs.
[[nodiscard]] inline std::string formatPrintf(const char* fmt, ...)
{
    if (!fmt) {
        return {};
    }
    std::array<char, 512> stackBuf{};
    va_list args;
    va_start(args, fmt);
    va_list argsCopy;
    va_copy(argsCopy, args);
    const int needed = std::vsnprintf(stackBuf.data(), stackBuf.size(), fmt, args);
    va_end(args);

    if (needed < 0) {
        va_end(argsCopy);
        return {};
    }
    if (static_cast<size_t>(needed) < stackBuf.size()) {
        va_end(argsCopy);
        return std::string(stackBuf.data(), static_cast<size_t>(needed));
    }

    std::string out(static_cast<size_t>(needed), '\0');
    std::vsnprintf(out.data(), out.size() + 1, fmt, argsCopy);
    va_end(argsCopy);
    return out;
}

} // namespace framedag_common

// Function-local singleton avoids static initialization/destruction order fiasco
// while keeping DECLARE_LOGGER() / DEFINE_LOGGER() / ELOG_* source-compatible.
#define DECLARE_LOGGER() \
    static std::shared_ptr<spdlog::logger>& loggerInstance();

#define DEFINE_LOGGER(ns, logName) \
    std::shared_ptr<spdlog::logger>& ns::loggerInstance() \
    { \
        static std::shared_ptr<spdlog::logger> instance = framedag_common::getOrCreateLogger(logName); \
        return instance; \
    }

#define DEFINE_TEMPLATE_LOGGER(templateArg, ns, logName) \
    templateArg std::shared_ptr<spdlog::logger>& ns::loggerInstance() \
    { \
        static std::shared_ptr<spdlog::logger> instance = framedag_common::getOrCreateLogger(logName); \
        return instance; \
    }

#define ELOG_LEVEL_LOG2(logObj, spdLevel, fmt, ...) \
    do { \
        auto& _framedag_log = (logObj); \
        if (_framedag_log && _framedag_log->should_log(spdLevel)) { \
            _framedag_log->log(spdLevel, "{}", framedag_common::formatPrintf(fmt __VA_OPT__(,) __VA_ARGS__)); \
        } \
    } while (0)

#define ELOG_TRACE2(logObj, fmt, ...) ELOG_LEVEL_LOG2(logObj, spdlog::level::trace, fmt __VA_OPT__(,) __VA_ARGS__)
#define ELOG_DEBUG2(logObj, fmt, ...) ELOG_LEVEL_LOG2(logObj, spdlog::level::debug, fmt __VA_OPT__(,) __VA_ARGS__)
#define ELOG_INFO2(logObj, fmt, ...)  ELOG_LEVEL_LOG2(logObj, spdlog::level::info, fmt __VA_OPT__(,) __VA_ARGS__)
#define ELOG_WARN2(logObj, fmt, ...)  ELOG_LEVEL_LOG2(logObj, spdlog::level::warn, fmt __VA_OPT__(,) __VA_ARGS__)
#define ELOG_ERROR2(logObj, fmt, ...) ELOG_LEVEL_LOG2(logObj, spdlog::level::err, fmt __VA_OPT__(,) __VA_ARGS__)
#define ELOG_FATAL2(logObj, fmt, ...) ELOG_LEVEL_LOG2(logObj, spdlog::level::critical, fmt __VA_OPT__(,) __VA_ARGS__)

#define ELOG_TRACE(fmt, ...) ELOG_TRACE2(loggerInstance(), fmt __VA_OPT__(,) __VA_ARGS__)
#define ELOG_DEBUG(fmt, ...) ELOG_DEBUG2(loggerInstance(), fmt __VA_OPT__(,) __VA_ARGS__)
#define ELOG_INFO(fmt, ...)  ELOG_INFO2(loggerInstance(), fmt __VA_OPT__(,) __VA_ARGS__)
#define ELOG_WARN(fmt, ...)  ELOG_WARN2(loggerInstance(), fmt __VA_OPT__(,) __VA_ARGS__)
#define ELOG_ERROR(fmt, ...) ELOG_ERROR2(loggerInstance(), fmt __VA_OPT__(,) __VA_ARGS__)
#define ELOG_FATAL(fmt, ...) ELOG_FATAL2(loggerInstance(), fmt __VA_OPT__(,) __VA_ARGS__)

#define ELOG_TRACE_T(fmt, ...) ELOG_TRACE2(loggerInstance(), "(%p) " fmt, static_cast<const void*>(this) __VA_OPT__(,) __VA_ARGS__)
#define ELOG_DEBUG_T(fmt, ...) ELOG_DEBUG2(loggerInstance(), "(%p) " fmt, static_cast<const void*>(this) __VA_OPT__(,) __VA_ARGS__)
#define ELOG_INFO_T(fmt, ...)  ELOG_INFO2(loggerInstance(), "(%p) " fmt, static_cast<const void*>(this) __VA_OPT__(,) __VA_ARGS__)
#define ELOG_WARN_T(fmt, ...)  ELOG_WARN2(loggerInstance(), "(%p) " fmt, static_cast<const void*>(this) __VA_OPT__(,) __VA_ARGS__)
#define ELOG_ERROR_T(fmt, ...) ELOG_ERROR2(loggerInstance(), "(%p) " fmt, static_cast<const void*>(this) __VA_OPT__(,) __VA_ARGS__)
#define ELOG_FATAL_T(fmt, ...) ELOG_FATAL2(loggerInstance(), "(%p) " fmt, static_cast<const void*>(this) __VA_OPT__(,) __VA_ARGS__)

// Modern type-safe fmt-style logging macros (compile-time format checks via spdlog/fmt).
#define FRAMEDAG_LOG_TRACE(fmt, ...) do { auto& _l = loggerInstance(); if (_l && _l->should_log(spdlog::level::trace)) _l->trace(fmt __VA_OPT__(,) __VA_ARGS__); } while (0)
#define FRAMEDAG_LOG_DEBUG(fmt, ...) do { auto& _l = loggerInstance(); if (_l && _l->should_log(spdlog::level::debug)) _l->debug(fmt __VA_OPT__(,) __VA_ARGS__); } while (0)
#define FRAMEDAG_LOG_INFO(fmt, ...)  do { auto& _l = loggerInstance(); if (_l && _l->should_log(spdlog::level::info))  _l->info(fmt __VA_OPT__(,) __VA_ARGS__); } while (0)
#define FRAMEDAG_LOG_WARN(fmt, ...)  do { auto& _l = loggerInstance(); if (_l && _l->should_log(spdlog::level::warn))  _l->warn(fmt __VA_OPT__(,) __VA_ARGS__); } while (0)
#define FRAMEDAG_LOG_ERROR(fmt, ...) do { auto& _l = loggerInstance(); if (_l && _l->should_log(spdlog::level::err))   _l->error(fmt __VA_OPT__(,) __VA_ARGS__); } while (0)

#define ELOG_IS_TRACE_ENABLED() (loggerInstance() && loggerInstance()->should_log(spdlog::level::trace))
#define ELOG_IS_DEBUG_ENABLED() (loggerInstance() && loggerInstance()->should_log(spdlog::level::debug))
#define ELOG_IS_INFO_ENABLED()  (loggerInstance() && loggerInstance()->should_log(spdlog::level::info))
#define ELOG_IS_WARN_ENABLED()  (loggerInstance() && loggerInstance()->should_log(spdlog::level::warn))
#define ELOG_IS_ERROR_ENABLED() (loggerInstance() && loggerInstance()->should_log(spdlog::level::err))
#define ELOG_IS_FATAL_ENABLED() (loggerInstance() && loggerInstance()->should_log(spdlog::level::critical))

#endif /* ERIZO_SRC_ERIZO_LOGGER_H_ */
