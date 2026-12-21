// Copyright (C) <2018> Intel Corporation
//
// SPDX-License-Identifier: Apache-2.0

// Modernized C++20 spdlog-based logger replacing legacy log4cxx.

#ifndef ERIZO_SRC_ERIZO_LOGGER_H_
#define ERIZO_SRC_ERIZO_LOGGER_H_

#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>

#include <spdlog/sinks/stdout_color_sinks.h>
#include <spdlog/spdlog.h>

namespace owt_common {

inline std::shared_ptr<spdlog::logger> getOrCreateLogger(const std::string& name) {
    if (auto existing = spdlog::get(name)) {
        return existing;
    }
    try {
        return spdlog::stdout_color_mt(name);
    } catch (const spdlog::spdlog_ex&) {
        if (auto existing = spdlog::get(name)) {
            return existing;
        }
        return spdlog::default_logger();
    }
}

} // namespace owt_common

#define DECLARE_LOGGER() \
    static std::shared_ptr<spdlog::logger> logger;

#define DEFINE_LOGGER(ns, logName) \
    std::shared_ptr<spdlog::logger> ns::logger = owt_common::getOrCreateLogger(logName);

#define DEFINE_TEMPLATE_LOGGER(templateArg, ns, logName) \
    templateArg std::shared_ptr<spdlog::logger> ns::logger = owt_common::getOrCreateLogger(logName);

#define ELOG_MAX_BUFFER_SIZE 30000

#define SPRINTF_ELOG_MSG(buffer, fmt, ...) \
    char buffer[ELOG_MAX_BUFFER_SIZE]; \
    std::snprintf(buffer, ELOG_MAX_BUFFER_SIZE, fmt, ##__VA_ARGS__);

#define ELOG_LEVEL_LOG2(logObj, spdLevel, fmt, ...) \
    do { \
        if ((logObj) && (logObj)->should_log(spdLevel)) { \
            SPRINTF_ELOG_MSG(__tmp, fmt, ##__VA_ARGS__); \
            (logObj)->log(spdLevel, "{}", __tmp); \
        } \
    } while (0)

#define ELOG_TRACE2(logObj, fmt, ...) ELOG_LEVEL_LOG2(logObj, spdlog::level::trace, fmt, ##__VA_ARGS__)
#define ELOG_DEBUG2(logObj, fmt, ...) ELOG_LEVEL_LOG2(logObj, spdlog::level::debug, fmt, ##__VA_ARGS__)
#define ELOG_INFO2(logObj, fmt, ...)  ELOG_LEVEL_LOG2(logObj, spdlog::level::info, fmt, ##__VA_ARGS__)
#define ELOG_WARN2(logObj, fmt, ...)  ELOG_LEVEL_LOG2(logObj, spdlog::level::warn, fmt, ##__VA_ARGS__)
#define ELOG_ERROR2(logObj, fmt, ...) ELOG_LEVEL_LOG2(logObj, spdlog::level::err, fmt, ##__VA_ARGS__)
#define ELOG_FATAL2(logObj, fmt, ...) ELOG_LEVEL_LOG2(logObj, spdlog::level::critical, fmt, ##__VA_ARGS__)

#define ELOG_TRACE(fmt, ...) ELOG_TRACE2(logger, fmt, ##__VA_ARGS__)
#define ELOG_DEBUG(fmt, ...) ELOG_DEBUG2(logger, fmt, ##__VA_ARGS__)
#define ELOG_INFO(fmt, ...)  ELOG_INFO2(logger, fmt, ##__VA_ARGS__)
#define ELOG_WARN(fmt, ...)  ELOG_WARN2(logger, fmt, ##__VA_ARGS__)
#define ELOG_ERROR(fmt, ...) ELOG_ERROR2(logger, fmt, ##__VA_ARGS__)
#define ELOG_FATAL(fmt, ...) ELOG_FATAL2(logger, fmt, ##__VA_ARGS__)

#define ELOG_TRACE_T(fmt, ...) ELOG_TRACE2(logger, "(%p)" fmt, static_cast<const void*>(this), ##__VA_ARGS__)
#define ELOG_DEBUG_T(fmt, ...) ELOG_DEBUG2(logger, "(%p)" fmt, static_cast<const void*>(this), ##__VA_ARGS__)
#define ELOG_INFO_T(fmt, ...)  ELOG_INFO2(logger, "(%p)" fmt, static_cast<const void*>(this), ##__VA_ARGS__)
#define ELOG_WARN_T(fmt, ...)  ELOG_WARN2(logger, "(%p)" fmt, static_cast<const void*>(this), ##__VA_ARGS__)
#define ELOG_ERROR_T(fmt, ...) ELOG_ERROR2(logger, "(%p)" fmt, static_cast<const void*>(this), ##__VA_ARGS__)
#define ELOG_FATAL_T(fmt, ...) ELOG_FATAL2(logger, "(%p)" fmt, static_cast<const void*>(this), ##__VA_ARGS__)

#define ELOG_IS_TRACE_ENABLED() (logger && logger->should_log(spdlog::level::trace))
#define ELOG_IS_DEBUG_ENABLED() (logger && logger->should_log(spdlog::level::debug))
#define ELOG_IS_INFO_ENABLED()  (logger && logger->should_log(spdlog::level::info))
#define ELOG_IS_WARN_ENABLED()  (logger && logger->should_log(spdlog::level::warn))
#define ELOG_IS_ERROR_ENABLED() (logger && logger->should_log(spdlog::level::err))
#define ELOG_IS_FATAL_ENABLED() (logger && logger->should_log(spdlog::level::critical))

#endif /* ERIZO_SRC_ERIZO_LOGGER_H_ */
