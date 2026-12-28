#pragma once
#include "Common.h"

namespace miau {

class Logger {
public:
    explicit Logger(std::filesystem::path path) : path_(std::move(path)) {}
    void Line(const std::wstring& text) const;

private:
    std::filesystem::path path_;
    mutable std::mutex mutex_;
};

} // namespace miau
