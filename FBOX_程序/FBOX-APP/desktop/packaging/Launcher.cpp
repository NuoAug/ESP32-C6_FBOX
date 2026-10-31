// Native single-file launcher. Qt remains dynamically linked and replaceable in
// the extracted runtime directory; deployment does not require a Qt installation.
#define WIN32_LEAN_AND_MEAN
// clang-format off
#include <windows.h> // Win32 types must be declared before bcrypt and shell headers.
#include <bcrypt.h>
#include <shellapi.h>
#include <shlobj.h>
// clang-format on
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>
#pragma comment(lib, "bcrypt.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "user32.lib")
namespace fs = std::filesystem;

static std::string hash(const unsigned char *bytes, size_t size) {
    BCRYPT_ALG_HANDLE algorithm = nullptr;
    BCRYPT_HASH_HANDLE handle = nullptr;
    if (BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0) < 0)
        throw std::runtime_error("hash provider");
    unsigned char digest[32];
    const auto created = BCryptCreateHash(algorithm, &handle, nullptr, 0, nullptr, 0, 0);
    const bool ok = created >= 0 && size <= 0xffffffffULL &&
                    BCryptHashData(handle, const_cast<PUCHAR>(bytes), ULONG(size), 0) >= 0 &&
                    BCryptFinishHash(handle, digest, 32, 0) >= 0;
    if (handle)
        BCryptDestroyHash(handle);
    BCryptCloseAlgorithmProvider(algorithm, 0);
    if (!ok)
        throw std::runtime_error("hash failed");
    std::ostringstream result;
    for (auto byte : digest)
        result << std::hex << std::setw(2) << std::setfill('0') << int(byte);
    return result.str();
}
static std::wstring wide(const std::string &value) {
    int count =
        MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(), int(value.size()), nullptr, 0);
    if (!count)
        throw std::runtime_error("invalid UTF-8 path");
    std::wstring out(count, 0);
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(), int(value.size()), out.data(), count);
    return out;
}
static std::wstring quote(const std::wstring &arg) {
    std::wstring result = L"\"";
    int slashes = 0;
    for (wchar_t ch : arg) {
        if (ch == L'\\') {
            ++slashes;
            continue;
        }
        if (ch == L'\"')
            result.append(slashes * 2 + 1, L'\\');
        else
            result.append(slashes, L'\\');
        slashes = 0;
        result += ch;
    }
    result.append(slashes * 2, L'\\');
    return result + L'\"';
}
int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int) {
    HANDLE mutex = nullptr;
    try {
        const auto resource = FindResourceW(instance, MAKEINTRESOURCEW(101), MAKEINTRESOURCEW(10));
        if (!resource)
            throw std::runtime_error("payload missing");
        const auto size = SizeofResource(instance, resource);
        auto *begin = static_cast<const unsigned char *>(LockResource(LoadResource(instance, resource)));
        const std::string digest = hash(begin, size);
        const auto *cursor = begin;
        const auto *end = begin + size;
        auto u32 = [&]() {
            if (end - cursor < 4)
                throw std::runtime_error("bad package");
            uint32_t n;
            memcpy(&n, cursor, 4);
            cursor += 4;
            return n;
        };
        PWSTR local = nullptr;
        if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &local)))
            throw std::runtime_error("cache unavailable");
        fs::path root = fs::path(local) / L"FBOX" / L"runtime";
        CoTaskMemFree(local);
        // Honor this workstation's explicit cache location; other PCs use LocalAppData.
        const fs::path requested = L"D:\\Desktop\\Project\\Log-Cache";
        if (fs::is_directory(requested))
            root = requested / L"FBOX-APP-runtime";
        root /= wide(digest.substr(0, 24));
        fs::create_directories(root);
        mutex = CreateMutexW(nullptr, FALSE, (L"Local\\FBOX-package-" + wide(digest.substr(0, 24))).c_str());
        const DWORD lockResult = mutex ? WaitForSingleObject(mutex, 60000) : WAIT_FAILED;
        if (lockResult != WAIT_OBJECT_0 && lockResult != WAIT_ABANDONED)
            throw std::runtime_error("package busy");
        const uint32_t count = u32();
        if (count > 3000)
            throw std::runtime_error("bad file count");
        for (uint32_t i = 0; i < count; ++i) {
            const auto nameLength = u32(), length = u32();
            if (nameLength > 1024 || size_t(end - cursor) < size_t(nameLength) + length)
                throw std::runtime_error("truncated package");
            std::string name(reinterpret_cast<const char *>(cursor), nameLength);
            cursor += nameLength;
            fs::path relative = wide(name);
            if (relative.is_absolute() || relative.has_root_name())
                throw std::runtime_error("absolute path");
            for (const auto &part : relative)
                if (part == L"..")
                    throw std::runtime_error("path traversal");
            const auto target = root / relative;
            bool current = false;
            if (fs::is_regular_file(target) && fs::file_size(target) == length) {
                std::ifstream input(target, std::ios::binary);
                std::vector<unsigned char> existing(length);
                input.read(reinterpret_cast<char *>(existing.data()), length);
                current = bool(input) && hash(existing.data(), length) == hash(cursor, length);
            }
            if (!current) {
                fs::create_directories(target.parent_path());
                std::ofstream output(target, std::ios::binary | std::ios::trunc);
                output.write(reinterpret_cast<const char *>(cursor), length);
                if (!output)
                    throw std::runtime_error("runtime write failed");
            }
            cursor += length;
        }
        if (cursor != end)
            throw std::runtime_error("invalid package tail");
        ReleaseMutex(mutex);
        CloseHandle(mutex);
        mutex = nullptr;
        const auto executable = root / L"FboxConsole.exe";
        std::wstring command = quote(executable.wstring());
        int argc = 0;
        auto argv = CommandLineToArgvW(GetCommandLineW(), &argc);
        for (int i = 1; i < argc; ++i)
            command += L" " + quote(argv[i]);
        LocalFree(argv);
        STARTUPINFOW startup{sizeof(startup)};
        PROCESS_INFORMATION process{};
        if (!CreateProcessW(executable.c_str(), command.data(), nullptr, nullptr, FALSE, 0, nullptr,
                            root.c_str(), &startup, &process))
            throw std::runtime_error("application launch failed");
        CloseHandle(process.hThread);
        WaitForSingleObject(process.hProcess, INFINITE);
        DWORD code = 0;
        GetExitCodeProcess(process.hProcess, &code);
        CloseHandle(process.hProcess);
        return int(code);
    } catch (const std::exception &error) {
        if (mutex) {
            ReleaseMutex(mutex);
            CloseHandle(mutex);
        }
        MessageBoxW(nullptr, wide(std::string("FBOX 启动失败：") + error.what()).c_str(), L"FBOX",
                    MB_ICONERROR);
        return 1;
    }
}
