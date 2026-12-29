#pragma once
#include <array>
#include <cstddef>

namespace miau {

enum class Language : std::size_t { Spanish, English, Portuguese, French };
inline constexpr std::array languageCodes{L"es", L"en", L"pt-BR", L"fr"};

// The UI and artwork workers share the language of the active portable profile.
void SetLanguage(Language language);
const wchar_t* Tr(const wchar_t* spanish);

} // namespace miau
