#pragma once

#include "../menu/context_menu.h"
#include "../comum/wsm-desktop-transport.h"
#include <shlobj.h>
#include <algorithm>
#include <charconv>
#include <sstream>
#include <string_view>

namespace wsm_dock {

inline std::string Request(const std::string& request) {
    return wsm_transport::request(request);
}

struct Menu {
    std::string token;
    bool streamed=false;
    std::vector<ctxmenu::Item> items;
};

inline int Number(std::string_view field) {
    int value = -1;
    const auto result = std::from_chars(field.data(), field.data() + field.size(), value);
    return result.ec == std::errc{} && result.ptr == field.data() + field.size() ? value : -1;
}

inline std::wstring Text(std::string_view value) {
    if (value.empty()) return {};
    const int size = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(), static_cast<int>(value.size()), nullptr, 0);
    if (!size) return {};
    std::wstring result(size, L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(), static_cast<int>(value.size()), result.data(), size);
    return result;
}

inline bool Token(std::string_view value) {
    if (value.size() != 36) return false;
    for (size_t i = 0; i < value.size(); ++i) {
        const auto c = value[i];
        if (i == 8 || i == 13 || i == 18 || i == 23) { if (c != '-') return false; }
        else if (!((c >= '0' && c <= '9') || (c >= 'A' && c <= 'F') || (c >= 'a' && c <= 'f'))) return false;
    }
    return true;
}

inline Menu Decode(std::string response) {
    std::istringstream lines(std::move(response));
    std::string line;
    if (!std::getline(lines, line) || !line.starts_with("OK\t") || !Token(std::string_view(line).substr(3))) return {};
    Menu menu{line.substr(3)};
    struct Row { int id; int parent; ctxmenu::Item item; };
    std::vector<Row> rows;
    int previous = 0;
    while (std::getline(lines, line)) {
        const auto a = line.find('\t');
        const auto b = a == line.npos ? line.npos : line.find('\t', a + 1);
        const auto c = b == line.npos ? line.npos : line.find('\t', b + 1);
        if (c == line.npos || rows.size() >= 180) return {menu.token};
        const std::string_view row(line);
        const int id = Number(row.substr(0, a));
        const int parent = Number(row.substr(a + 1, b - a - 1));
        const int flags = Number(row.substr(b + 1, c - b - 1));
        if (id <= previous || id > 180 || parent < 0 || parent >= id || flags < 0 || flags > 7) return {menu.token};
        previous = id;
        ctxmenu::Item item;
        item.label = Text(row.substr(c + 1));
        item.separator = (flags & 4) != 0;
        item.checked = (flags & 2) != 0;
        item.disabled = (flags & 1) != 0;
        if (!item.separator && item.label.empty()) return {menu.token};
        item.id = item.separator || item.disabled ? 0 : id;
        rows.push_back({id, parent, std::move(item)});
    }
    for (auto it = rows.rbegin(); it != rows.rend(); ++it) {
        if (!it->parent) {
            menu.items.insert(menu.items.begin(), std::move(it->item));
            continue;
        }
        const auto parent = std::find_if(rows.begin(), rows.end(), [&](const Row& row) { return row.id == it->parent; });
        if (parent == rows.end() || parent->item.separator) return {menu.token};
        parent->item.id = 0;
        parent->item.sub.insert(parent->item.sub.begin(), std::move(it->item));
    }
    return menu;
}

inline Menu Open(const std::wstring& id,POINT anchor,int side) {
    constexpr std::wstring_view prefix = L"aumid:wsm.app.";
    if (!id.starts_with(prefix)) return {};
    const auto bundle = std::wstring_view(id).substr(prefix.size());
    if (bundle.empty() || bundle.size() > 160 ||
        bundle.find_first_not_of(L"abcdefghijklmnopqrstuvwxyz0123456789.-_") != bundle.npos) return {};
    std::string request = "OPEN ";
    for (const wchar_t c : bundle) request.push_back(static_cast<char>(c));
    request+=" "+std::to_string(anchor.x)+" "+std::to_string(anchor.y)+" "+std::to_string(side);
    const auto response=Request(request);
    constexpr std::string_view native="OK\tNATIVE\t";
    if(response.starts_with(native)&&response.size()==native.size()+37&&response.back()=='\n'&&Token(std::string_view(response).substr(native.size(),36))){
        Menu m;m.token=response.substr(native.size(),36);m.streamed=true;return m;
    }
    return {};
}

inline void Finish(const std::string& token, int choice) {
    if (!Token(token)) return;
    Request(choice > 0 ? "ACT " + token + " " + std::to_string(choice) : "CANCEL " + token);
}

}  // namespace wsm_dock
