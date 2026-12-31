#include "activity.h"

#include <cstdio>
#include <mutex>

static std::mutex g_m;
static std::function<void(const std::string&)> g_sink;

void report(const std::string& line) {
    std::lock_guard<std::mutex> l(g_m);
    if (g_sink) g_sink(line);
    else printf("%s\n", line.c_str());
}

void report_to(std::function<void(const std::string&)> sink) {
    std::lock_guard<std::mutex> l(g_m);
    g_sink = std::move(sink);
}
