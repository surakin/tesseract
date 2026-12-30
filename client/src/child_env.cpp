#include <tesseract/child_env.h>

#include <algorithm>
#include <array>
#include <cwctype>
#include <mutex>
#include <optional>
#include <string_view>

#if defined(_WIN32)
// shellapi.h before shldisp.h: it renames ShellExecute, declaration and call
// alike.
#include <windows.h>
#include <shellapi.h>
#include <exdisp.h>
#include <servprov.h>
#include <shldisp.h>
#include <shlguid.h>
#include <shlobj.h>
#include <wrl/client.h>
#else
#include <cstdlib>
extern char** environ;
#endif

namespace tesseract
{
namespace
{

#if defined(_WIN32)
// Windows names are case-insensitive, so these two cover the lower-case forms.
constexpr std::array<const wchar_t*, 2> kVars = {L"HTTPS_PROXY", L"HTTP_PROXY"};
using Value = std::optional<std::wstring>;

Value read_var(const wchar_t* name)
{
    SetLastError(ERROR_SUCCESS);
    const DWORD n = GetEnvironmentVariableW(name, nullptr, 0);
    if (n == 0)
    {
        return GetLastError() == ERROR_ENVVAR_NOT_FOUND ? Value{} : Value{std::wstring{}};
    }
    std::wstring v(n, L'\0');
    v.resize(GetEnvironmentVariableW(name, v.data(), n));
    return v;
}
#else
constexpr std::array<const char*, 4> kVars = {"HTTPS_PROXY", "HTTP_PROXY", "https_proxy",
                                              "http_proxy"};
using Value = std::optional<std::string>;

Value read_var(const char* name)
{
    const char* v = std::getenv(name);
    return v ? Value{v} : Value{};
}
#endif

std::once_flag g_once;
std::optional<std::array<Value, kVars.size()>> g_original;

#if defined(_WIN32)
using Microsoft::WRL::ComPtr;

struct Bstr
{
    explicit Bstr(const wchar_t* text) : value(SysAllocString(text))
    {
    }
    ~Bstr()
    {
        SysFreeString(value);
    }
    Bstr(const Bstr&) = delete;
    Bstr& operator=(const Bstr&) = delete;
    BSTR value;
};

VARIANT as_variant(BSTR text)
{
    VARIANT v;
    VariantInit(&v);
    v.vt = VT_BSTR;
    v.bstrVal = text; // borrowed: the Bstr frees it
    return v;
}

// The Shell.Application object living in the desktop's Explorer process.
ComPtr<IShellDispatch2> desktop_shell()
{
    ComPtr<IShellWindows> windows;
    if (FAILED(CoCreateInstance(CLSID_ShellWindows, nullptr, CLSCTX_LOCAL_SERVER,
                                IID_PPV_ARGS(&windows))))
    {
        return {};
    }
    VARIANT empty;
    VariantInit(&empty);
    long hwnd = 0;
    ComPtr<IDispatch> desktop;
    if (windows->FindWindowSW(&empty, &empty, SWC_DESKTOP, &hwnd, SWFO_NEEDDISPATCH, &desktop) !=
        S_OK)
    {
        return {};
    }
    ComPtr<IServiceProvider> provider;
    ComPtr<IShellBrowser> browser;
    ComPtr<IShellView> view;
    ComPtr<IDispatch> background;
    ComPtr<IShellFolderViewDual> folder;
    ComPtr<IDispatch> application;
    ComPtr<IShellDispatch2> shell;
    if (FAILED(desktop.As(&provider)) ||
        FAILED(provider->QueryService(SID_STopLevelBrowser, IID_PPV_ARGS(&browser))) ||
        FAILED(browser->QueryActiveShellView(&view)) ||
        FAILED(view->GetItemObject(SVGIO_BACKGROUND, IID_PPV_ARGS(&background))) ||
        FAILED(background.As(&folder)) || FAILED(folder->get_Application(&application)) ||
        FAILED(application.As(&shell)))
    {
        return {};
    }
    return shell;
}

bool explorer_open(const std::wstring& target)
{
    ComPtr<IShellDispatch2> shell = desktop_shell();
    if (!shell)
    {
        return false;
    }
    // So the program Explorer starts can come to the front.
    CoAllowSetForegroundWindow(shell.Get(), nullptr);
    const Bstr file(target.c_str());
    const Bstr verb(L"open");
    VARIANT unset;
    VariantInit(&unset);
    VARIANT show;
    VariantInit(&show);
    show.vt = VT_I4;
    show.lVal = SW_SHOWNORMAL;
    return shell->ShellExecute(file.value, unset, unset, as_variant(verb.value), show) == S_OK;
}
#endif

} // namespace

void remember_launch_proxy_env()
{
    std::call_once(g_once,
                   []
                   {
                       auto& original = g_original.emplace();
                       for (std::size_t i = 0; i < kVars.size(); ++i)
                       {
                           original[i] = read_var(kVars[i]);
                       }
                   });
}

bool proxy_env_overridden()
{
    if (!g_original)
    {
        return false;
    }
    for (std::size_t i = 0; i < kVars.size(); ++i)
    {
        if (read_var(kVars[i]) != (*g_original)[i])
        {
            return true;
        }
    }
    return false;
}

#if defined(_WIN32)
std::wstring child_environment_block()
{
    if (!proxy_env_overridden())
    {
        return {};
    }
    std::vector<std::wstring> entries;
    if (wchar_t* all = GetEnvironmentStringsW())
    {
        for (const wchar_t* e = all; *e; e += entries.back().size() + 1)
        {
            entries.emplace_back(e);
        }
        FreeEnvironmentStringsW(all);
    }
    std::vector<std::pair<std::wstring, Value>> replacements;
    for (std::size_t i = 0; i < kVars.size(); ++i)
    {
        replacements.emplace_back(kVars[i], (*g_original)[i]);
    }
    return detail::environment_block(entries, replacements);
}

bool shell_open(const std::wstring& target)
{
    if (!proxy_env_overridden())
    {
        const HINSTANCE hi =
            ShellExecuteW(nullptr, L"open", target.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        return reinterpret_cast<INT_PTR>(hi) > 32;
    }
    const HRESULT init = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const bool opened = explorer_open(target);
    if (SUCCEEDED(init))
    {
        CoUninitialize();
    }
    return opened;
}
#else
std::vector<std::string> child_environment()
{
    std::vector<std::string> env;
    for (char** e = environ; e && *e; ++e)
    {
        const std::string_view entry = *e;
        const std::string_view name = entry.substr(0, entry.find('='));
        bool replaced = false;
        for (const char* var : kVars)
        {
            replaced = replaced || (g_original && name == var);
        }
        if (!replaced)
        {
            env.emplace_back(entry);
        }
    }
    for (std::size_t i = 0; g_original && i < kVars.size(); ++i)
    {
        if ((*g_original)[i])
        {
            env.push_back(std::string(kVars[i]) + "=" + *(*g_original)[i]);
        }
    }
    return env;
}
#endif

namespace detail
{

std::wstring environment_block(
    const std::vector<std::wstring>& entries,
    const std::vector<std::pair<std::wstring, std::optional<std::wstring>>>& replacements)
{
    const auto same_name = [](std::wstring_view a, std::wstring_view b)
    {
        return std::ranges::equal(a, b,
                                  [](wchar_t x, wchar_t y)
                                  {
                                      return std::towupper(x) == std::towupper(y);
                                  });
    };
    std::wstring block;
    const auto append = [&block](const std::wstring& entry)
    {
        block += entry;
        block += L'\0';
    };
    for (const auto& entry : entries)
    {
        // From 1: the hidden per-drive entries start with '='.
        const std::wstring_view name = std::wstring_view(entry).substr(0, entry.find(L'=', 1));
        const bool replaced = std::ranges::any_of(replacements,
                                                  [&](const auto& r)
                                                  {
                                                      return same_name(name, r.first);
                                                  });
        if (!replaced)
        {
            append(entry);
        }
    }
    for (const auto& [name, value] : replacements)
    {
        if (value)
        {
            append(name + L"=" + *value);
        }
    }
    if (block.empty())
    {
        block += L'\0';
    }
    block += L'\0';
    return block;
}

} // namespace detail

} // namespace tesseract
