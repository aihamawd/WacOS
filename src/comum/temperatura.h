// Unidade da temperatura (issues #247 e #264): ajustes.txt temperatura=auto|c|f.
// Automático segue a região do Windows, como o Mac: sistema de medidas dos EUA (LOCALE_IMEASURE = 1) em Fahrenheit,
// o resto em Celsius. A previsão continua vindo e ficando guardada em Celsius; só o número mostrado muda.
#pragma once
#include <windows.h>
#include <string>

namespace temperatura {

inline bool Fahrenheit(const std::wstring& ajuste) {
    if (ajuste == L"f") return true;
    if (ajuste == L"c") return false;
    DWORD m = 0;
    if (!GetLocaleInfoEx(LOCALE_NAME_USER_DEFAULT, LOCALE_IMEASURE | LOCALE_RETURN_NUMBER, (LPWSTR)&m, sizeof(m) / sizeof(wchar_t))) return false;
    return m == 1;
}

inline float Mostra(float celsius, bool f) { return f ? celsius * 9.f / 5.f + 32.f : celsius; }

}  // namespace temperatura
