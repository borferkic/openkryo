// OpenKryo's sensor service for Windows. Reading the processor's temperature takes a kernel
// driver and administrator rights, so this small program does only that, as a service, and
// OpenKryo itself runs as an ordinary app. It reads two registers of an Intel processor
// through PawnIO and its signed IntelMSR module, and never writes any.
//
//   openkryo-sensor               the service, started by Windows
//   openkryo-sensor --install     registers and starts it (the installer does this)
//   openkryo-sensor --uninstall   stops and removes it
//   openkryo-sensor --once        prints one reading, to check it by hand

#include <windows.h>
#include <sddl.h>
#include <winioctl.h>

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "../src/cpushare.h"

namespace {

constexpr wchar_t kService[] = L"OpenKryoSensor";
constexpr DWORD kPeriodMs = 2000;

// PawnIO's interface: a module is loaded into the open handle, then its functions are called
// by name with 64-bit values.
constexpr DWORD kPawnType = 41394;
constexpr DWORD kLoadBinary = CTL_CODE(kPawnType, 0x821, METHOD_BUFFERED, FILE_ANY_ACCESS);
constexpr DWORD kExecute = CTL_CODE(kPawnType, 0x841, METHOD_BUFFERED, FILE_ANY_ACCESS);

constexpr ULONG64 kTemperatureTarget = 0x1A2;  // TjMax in bits 23:16
constexpr ULONG64 kPackageThermStatus = 0x1B1; // degrees below TjMax in bits 22:16

std::wstring programPath() {
    wchar_t path[MAX_PATH * 4] = {};
    GetModuleFileNameW(nullptr, path, DWORD(std::size(path) - 1));
    return path;
}

class Processor {
public:
    ~Processor() { close(); }

    bool read(double &celsius) {
        if (m_device == INVALID_HANDLE_VALUE && !open())
            return false;
        ULONG64 target = 0, status = 0;
        if (!msr(kTemperatureTarget, target) || !msr(kPackageThermStatus, status)) {
            close(); // the driver may have been updated or restarted: open it again next time
            return false;
        }
        const int tjMax = int(target >> 16 & 0xff);
        if (tjMax < 50 || tjMax > 125)
            return false;
        celsius = tjMax - int(status >> 16 & 0x7f);
        return true;
    }

private:
    bool open() {
        const std::wstring program = programPath();
        const std::wstring module = program.substr(0, program.find_last_of(L'\\') + 1) + L"IntelMSR.bin";
        const HANDLE file = CreateFileW(module.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
        if (file == INVALID_HANDLE_VALUE)
            return false;
        std::vector<char> code(GetFileSize(file, nullptr) & 0xfffff);
        DWORD got = 0;
        const bool loaded = !code.empty() && ReadFile(file, code.data(), DWORD(code.size()), &got, nullptr) && got == code.size();
        CloseHandle(file);
        if (!loaded)
            return false;
        m_device = CreateFileW(L"\\\\.\\GLOBALROOT\\Device\\PawnIO", GENERIC_READ | GENERIC_WRITE,
                               FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
        if (m_device == INVALID_HANDLE_VALUE)
            return false;
        // The module refuses a processor that isn't Intel's, and then nothing is shown.
        if (!DeviceIoControl(m_device, kLoadBinary, code.data(), DWORD(code.size()), nullptr, 0, &got, nullptr)) {
            const DWORD error = GetLastError();
            close();
            SetLastError(error);
            return false;
        }
        return true;
    }

    void close() {
        if (m_device != INVALID_HANDLE_VALUE)
            CloseHandle(m_device);
        m_device = INVALID_HANDLE_VALUE;
    }

    bool msr(ULONG64 which, ULONG64 &value) {
        struct {
            char name[32] = "ioctl_read_msr";
            ULONG64 argument = 0;
        } request;
        static_assert(sizeof request == 40);
        request.argument = which;
        DWORD got = 0;
        return DeviceIoControl(m_device, kExecute, &request, sizeof request, &value, sizeof value, &got, nullptr)
               && got == sizeof value;
    }

    HANDLE m_device = INVALID_HANDLE_VALUE;
};

// Everyone signed in may read the value; only the system and administrators may write it.
volatile LONG64 *createShare() {
    SECURITY_ATTRIBUTES attributes{sizeof attributes, nullptr, FALSE};
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:P(A;;GA;;;SY)(A;;GA;;;BA)(A;;0x0004;;;AU)", SDDL_REVISION_1,
                                                              &attributes.lpSecurityDescriptor, nullptr))
        return nullptr;
    const HANDLE mapping = CreateFileMappingW(INVALID_HANDLE_VALUE, &attributes, PAGE_READWRITE, 0, sizeof(LONG64), CpuShare::kName);
    LocalFree(attributes.lpSecurityDescriptor);
    return mapping ? static_cast<volatile LONG64 *>(MapViewOfFile(mapping, FILE_MAP_WRITE, 0, 0, sizeof(LONG64))) : nullptr;
}

SERVICE_STATUS_HANDLE g_status;
HANDLE g_stop;

void report(DWORD state, DWORD error = NO_ERROR) {
    SERVICE_STATUS status{};
    status.dwServiceType = SERVICE_WIN32_OWN_PROCESS;
    status.dwCurrentState = state;
    status.dwControlsAccepted = state == SERVICE_RUNNING ? SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_SHUTDOWN : 0;
    status.dwWin32ExitCode = error;
    SetServiceStatus(g_status, &status);
}

DWORD WINAPI onControl(DWORD control, DWORD, void *, void *) {
    if (control == SERVICE_CONTROL_STOP || control == SERVICE_CONTROL_SHUTDOWN) {
        SetEvent(g_stop);
        return NO_ERROR;
    }
    return control == SERVICE_CONTROL_INTERROGATE ? NO_ERROR : ERROR_CALL_NOT_IMPLEMENTED;
}

void WINAPI serviceMain(DWORD, wchar_t **) {
    g_stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    g_status = RegisterServiceCtrlHandlerExW(kService, onControl, nullptr);
    if (!g_status)
        return;
    volatile LONG64 *share = createShare();
    if (!share)
        return report(SERVICE_STOPPED, GetLastError());
    report(SERVICE_RUNNING);
    {
        Processor processor;
        do {
            double celsius = 0;
            if (processor.read(celsius))
                InterlockedExchange64(share, CpuShare::pack(GetTickCount64(), celsius));
        } while (WaitForSingleObject(g_stop, kPeriodMs) == WAIT_TIMEOUT);
    }
    report(SERVICE_STOPPED);
}

int fail(const char *what) {
    const DWORD error = GetLastError();
    std::fprintf(stderr, "%s: error %lu\n", what, error);
    return error ? int(error) : 1;
}

int uninstall() {
    const SC_HANDLE manager = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!manager)
        return fail("service manager");
    const SC_HANDLE service = OpenServiceW(manager, kService, SERVICE_STOP | SERVICE_QUERY_STATUS | DELETE);
    if (!service)
        return GetLastError() == ERROR_SERVICE_DOES_NOT_EXIST ? 0 : fail("open service");
    SERVICE_STATUS status{};
    ControlService(service, SERVICE_CONTROL_STOP, &status);
    // Its file can only be replaced once it has really stopped.
    for (int i = 0; i < 50 && QueryServiceStatus(service, &status) && status.dwCurrentState != SERVICE_STOPPED; ++i)
        Sleep(200);
    if (!DeleteService(service) && GetLastError() != ERROR_SERVICE_MARKED_FOR_DELETE)
        return fail("delete service");
    CloseServiceHandle(service);
    CloseServiceHandle(manager);
    return 0;
}

int install() {
    if (const int error = uninstall())
        return error;
    const SC_HANDLE manager = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CREATE_SERVICE);
    if (!manager)
        return fail("service manager");
    const std::wstring command = L"\"" + programPath() + L"\"";
    const SC_HANDLE service = CreateServiceW(manager, kService, L"OpenKryo sensor", SERVICE_START | SERVICE_CHANGE_CONFIG,
                                             SERVICE_WIN32_OWN_PROCESS, SERVICE_AUTO_START, SERVICE_ERROR_NORMAL,
                                             command.c_str(), nullptr, nullptr, nullptr, nullptr, nullptr);
    if (!service)
        return fail("create service");
    wchar_t text[] = L"Reads the processor's temperature for OpenKryo.";
    SERVICE_DESCRIPTIONW description{text};
    ChangeServiceConfig2W(service, SERVICE_CONFIG_DESCRIPTION, &description);
    if (!StartServiceW(service, 0, nullptr))
        return fail("start service");
    CloseServiceHandle(service);
    CloseServiceHandle(manager);
    return 0;
}

int once() {
    double celsius = 0;
    if (!Processor().read(celsius))
        return fail("no reading");
    std::printf("%.0f\n", celsius);
    return 0;
}

} // namespace

int main(int argc, char **argv) {
    const std::string option = argc > 1 ? argv[1] : "";
    if (option == "--install")
        return install();
    if (option == "--uninstall")
        return uninstall();
    if (option == "--once")
        return once();
    wchar_t name[] = L"OpenKryoSensor";
    const SERVICE_TABLE_ENTRYW table[] = {{name, serviceMain}, {nullptr, nullptr}};
    return StartServiceCtrlDispatcherW(table) ? 0 : fail("this program is a Windows service");
}
