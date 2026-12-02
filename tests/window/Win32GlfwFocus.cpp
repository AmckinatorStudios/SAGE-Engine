#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <GLFW/glfw3.h>
#define GLFW_EXPOSE_NATIVE_WIN32
#include <GLFW/glfw3native.h>

#include <cstdio>
#include <cstdlib>
#include <string>

namespace {

struct GlfwSession {
    ~GlfwSession() { glfwTerminate(); }
};

struct PeerProcess {
    PROCESS_INFORMATION info{};
    HWND window = nullptr;

    ~PeerProcess() {
        if (!info.hProcess) return;
        if (window) PostMessageW(window, WM_CLOSE, 0, 0);
        if (WaitForSingleObject(info.hProcess, 2000) == WAIT_TIMEOUT) {
            TerminateProcess(info.hProcess, 1);
            WaitForSingleObject(info.hProcess, 2000);
        }
        CloseHandle(info.hThread);
        CloseHandle(info.hProcess);
    }
};

int RequireDesktop(const char* reason) {
    std::printf("Skipped: %s\n", reason);
    return 77;
}

int RunPeer(DWORD parentPid) {
    HANDLE parent = OpenProcess(SYNCHRONIZE, FALSE, parentPid);
    if (!parent) return 1;
    const std::string title = "SAGE GLFW focus peer " + std::to_string(parentPid);
    GLFWwindow* peer = glfwCreateWindow(160, 120, title.c_str(), nullptr, nullptr);
    // Pump native messages without running GLFW's modifier-key polling on the peer.
    while (peer && !glfwWindowShouldClose(peer) &&
           MsgWaitForMultipleObjects(1, &parent, FALSE, INFINITE, QS_ALLINPUT) == WAIT_OBJECT_0 + 1) {
        MSG message;
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
    }
    CloseHandle(parent);
    return peer ? 0 : 1;
}

int RunFocusTest() {
    GLFWwindow* local = glfwCreateWindow(160, 120, "SAGE GLFW focus test", nullptr, nullptr);
    if (!local) return RequireDesktop("cannot create the local window");

    wchar_t executable[MAX_PATH];
    const DWORD length = GetModuleFileNameW(nullptr, executable, MAX_PATH);
    if (length == 0 || length == MAX_PATH) return 1;
    const std::wstring parentPid = std::to_wstring(GetCurrentProcessId());
    const std::wstring peerTitle = L"SAGE GLFW focus peer " + parentPid;
    std::wstring commandLine = L"glfw-focus-test " + parentPid;
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PeerProcess peer;
    if (!CreateProcessW(executable, commandLine.data(), nullptr, nullptr, FALSE,
                        0, nullptr, nullptr, &startup, &peer.info)) return 1;
    for (int attempt = 0; attempt < 200 && !peer.window; ++attempt) {
        peer.window = FindWindowW(nullptr, peerTitle.c_str());
        if (WaitForSingleObject(peer.info.hProcess, 10) == WAIT_OBJECT_0) return 1;
    }
    if (!peer.window) return 1;

    const DWORD localThread = GetCurrentThreadId();
    DWORD peerPid = 0;
    const DWORD peerThread = GetWindowThreadProcessId(peer.window, &peerPid);
    if (peerPid != peer.info.dwProcessId) return 1;
    if (!AttachThreadInput(localThread, peerThread, TRUE))
        return RequireDesktop("cannot share the two Win32 input queues");

    const HWND localWindow = glfwGetWin32Window(local);
    int switches = 0;
    for (; switches < 20; ++switches) {
        SetActiveWindow(peer.window);
        if (GetActiveWindow() != peer.window) break;
        glfwPollEvents();
        glfwWaitEventsTimeout(0.001);
        SetActiveWindow(localWindow);
        if (GetActiveWindow() != localWindow) break;
        glfwPollEvents();
        glfwWaitEventsTimeout(0.001);
    }
    AttachThreadInput(localThread, peerThread, FALSE);
    if (switches == 0) return RequireDesktop("cannot activate both windows");
    std::printf("Completed %d cross-process focus round trips\n", switches);
    return switches == 20 ? 0 : 1;
}

} // namespace

int main(int argc, char** argv) {
    SetErrorMode(SEM_NOGPFAULTERRORBOX);
    if (!glfwInit()) return RequireDesktop("GLFW could not initialize");
    GlfwSession glfw;
    glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
    return argc == 2 ? RunPeer(std::strtoul(argv[1], nullptr, 10)) : RunFocusTest();
}
