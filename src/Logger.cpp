#include "Logger.h"
#include "HttpClient.h"
#include <fstream>
#include <iomanip>
#include <sstream>

namespace miau {

void Logger::Line(const std::wstring& text) const {
    std::scoped_lock lock(mutex_);
    SYSTEMTIME st{};
    GetLocalTime(&st);
    std::wostringstream prefix;
    prefix << std::setfill(L'0') << L'[' << st.wYear << L'-' << std::setw(2) << st.wMonth << L'-'
           << std::setw(2) << st.wDay << L' ' << std::setw(2) << st.wHour << L':' << std::setw(2)
           << st.wMinute << L':' << std::setw(2) << st.wSecond << L"] ";
    std::ofstream f(path_, std::ios::binary | std::ios::app);
    if (!f) return;
    const std::string utf8 = HttpClient::WideToUtf8(prefix.str() + text + L"\r\n");
    f.write(utf8.data(), static_cast<std::streamsize>(utf8.size()));
}

} // namespace miau
