#pragma warning(disable: 4996 4267 4244)
#include <windows.h>
#include <commctrl.h>
#include <objbase.h>
#include <commdlg.h>
#include <shlobj.h>
#include <shellapi.h>
#include <string>
#include <thread>
#include <atomic>
#include <filesystem>
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "comdlg32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "comctl32.lib")
#include "gui/gui.h"
#include "core/builder.h"

struct AppState {
    char jarPath[512] = "";
    char dllPath[512] = "";
    char cmakePath[512] = "";
    float progress = 0;
    std::string status;
    bool building = false;
    std::string error;
    bool done = false;
    bool enableLogging = false;
    JarAnalysis analysis;
    bool analyzed = false;
    bool analyzing = false;
};

static AppState g_state;
static std::atomic<bool> g_buildThread{false};
static HWND g_hwnd = nullptr;

static std::string selectFile(const char* filter, const char* title) {
    char file[MAX_PATH] = "";
    OPENFILENAMEA ofn = {};
    ofn.lStructSize = sizeof(ofn);
    ofn.lpstrFilter = filter;
    ofn.lpstrFile = file;
    ofn.nMaxFile = MAX_PATH;
    ofn.lpstrTitle = title;
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR;
    return GetOpenFileNameA(&ofn) ? file : "";
}

static std::string selectFolder(const char* title) {
    char path[MAX_PATH] = "";
    BROWSEINFOA bi = {};
    bi.lpszTitle = title;
    bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
    LPITEMIDLIST pidl = SHBrowseForFolderA(&bi);
    if (pidl) { SHGetPathFromIDListA(pidl, path); CoTaskMemFree(pidl); return path; }
    return "";
}

static void analyzeJar(const std::string& path) {
    if (path.empty() || !std::filesystem::exists(path)) return;
    g_state.analyzing = true;
    g_state.analyzed = false;
    g_state.status = "Analyzing...";
    std::thread([path]() {
        g_state.analysis = Builder::analyzeJar(path);
        g_state.analyzed = true;
        g_state.analyzing = false;
        if (g_state.analysis.valid) {
            g_state.status = g_state.analysis.platform + " | " +
                std::to_string(g_state.analysis.classCount) + " classes | JDK " + g_state.analysis.jdk;
        } else {
            g_state.status = "Invalid JAR file";
        }
    }).detach();
}

static void loadJar(const std::string& path) {
    strncpy(g_state.jarPath, path.c_str(), sizeof(g_state.jarPath) - 1);
    std::filesystem::path fp(path);
    strncpy(g_state.dllPath, (fp.parent_path() / (fp.stem().string() + ".dll")).string().c_str(), sizeof(g_state.dllPath) - 1);
    analyzeJar(path);
}

static void startBuild() {
    if (g_state.building) return;
    g_state.building = true;
    g_state.error.clear();
    g_state.done = false;
    g_state.progress = 0;
    g_state.status = "Building...";
    std::thread([]() {
        g_buildThread = true;
        BuildConfig cfg;
        cfg.jarPath = g_state.jarPath;
        cfg.dllPath = g_state.dllPath;
        cfg.mainClass = g_state.analysis.mainClass;
        cfg.cmakePath = g_state.cmakePath;
        cfg.enableLogging = g_state.enableLogging;
        Builder builder;
        auto result = builder.build(cfg, [](float p, const std::string& st) {
            g_state.progress = p;
            g_state.status = st;
        });
        if (result.success) {
            g_state.done = true;
            g_state.status = "Done!";
        } else {
            g_state.error = result.error;
            g_state.status = "Failed";
        }
        g_state.building = false;
        g_buildThread = false;
    }).detach();
}

static void renderMain() {
    auto& io = ImGui::GetIO();
    ImGui::SetNextWindowPos(ImVec2(0, 0));
    ImGui::SetNextWindowSize(io.DisplaySize);
    ImGui::Begin("##main", 0, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse);

    ImGui::PushStyleColor(ImGuiCol_Text, colAccent);
    ImGui::Text("jar-to-dll");
    ImGui::PopStyleColor();
    ImGui::SameLine();
    ImGui::PushStyleColor(ImGuiCol_Text, colDim);
    ImGui::Text("@killmyselfdeath");
    ImGui::PopStyleColor();

    ImGui::Spacing();

    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.06f, 0.06f, 0.08f, 1.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 4.0f);
    float dropH = strlen(g_state.jarPath) == 0 ? 50.0f : (g_state.analyzed ? 48.0f : 32.0f);
    ImGui::BeginChild("drop", ImVec2(-1, dropH), true);

    if (strlen(g_state.jarPath) == 0) {
        const char* txt = "Drop JAR or click";
        ImVec2 sz = ImGui::CalcTextSize(txt);
        ImGui::SetCursorPos(ImVec2((ImGui::GetWindowWidth() - sz.x) / 2, (dropH - sz.y) / 2));
        ImGui::PushStyleColor(ImGuiCol_Text, colDim);
        ImGui::Text("%s", txt);
        ImGui::PopStyleColor();
    } else {
        std::filesystem::path fp(g_state.jarPath);
        ImGui::Text("%s", fp.filename().string().c_str());
        ImGui::SameLine();
        ImGui::PushStyleColor(ImGuiCol_Text, colDim);
        ImGui::Text("-> %s", std::filesystem::path(g_state.dllPath).filename().string().c_str());
        ImGui::PopStyleColor();
        if (g_state.analyzed && g_state.analysis.valid) {
            ImGui::PushStyleColor(ImGuiCol_Text, colDim);
            ImGui::Text("%s | %d classes", g_state.analysis.platform.c_str(), g_state.analysis.classCount);
            ImGui::PopStyleColor();
        }
    }

    if (ImGui::IsWindowHovered() && ImGui::IsMouseClicked(0)) {
        auto p = selectFile("JAR\0*.jar\0", "Select JAR");
        if (!p.empty()) loadJar(p);
    }

    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();

    if (g_state.analyzed && g_state.analysis.valid) {
        if (!g_state.analysis.isValidMod) {
            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.6f, 0.2f, 1.0f));
            ImGui::Text("! No fabric.mod.json");
            ImGui::PopStyleColor();
        }
        if (g_state.analysis.hasMixins) {
            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.4f, 0.4f, 1.0f));
            ImGui::Text("! %d mixins skipped", g_state.analysis.mixinCount);
            ImGui::PopStyleColor();
        }
        if (!g_state.analysis.skippedClasses.empty()) {
            ImGui::PushStyleColor(ImGuiCol_Text, colDim);
            if (ImGui::TreeNode("skip", "Skipped: %d", (int)g_state.analysis.skippedClasses.size())) {
                for (auto& s : g_state.analysis.skippedClasses) ImGui::BulletText("%s", s.c_str());
                ImGui::TreePop();
            }
            ImGui::PopStyleColor();
        }
    }

    ImGui::Spacing();
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(2, 2));
    ImGui::Checkbox("Logging", &g_state.enableLogging);
    ImGui::PopStyleVar();
    ImGui::PushStyleColor(ImGuiCol_Text, colDim);
    if (ImGui::TreeNode("CMake")) {
        ImGui::PopStyleColor();
        ImGui::SetNextItemWidth(-50);
        ImGui::InputText("##cm", g_state.cmakePath, sizeof(g_state.cmakePath));
        ImGui::SameLine();
        if (ImGui::Button("...", ImVec2(40, 0))) {
            auto p = selectFolder("CMake");
            if (!p.empty()) strncpy(g_state.cmakePath, p.c_str(), sizeof(g_state.cmakePath) - 1);
        }
        ImGui::TreePop();
    } else ImGui::PopStyleColor();

    ImGui::Spacing();

    if (g_state.building) {
        guiProgress(g_state.progress, ImVec2(-1, 4));
        ImGui::PushStyleColor(ImGuiCol_Text, colDim);
        ImGui::Text("%s", g_state.status.c_str());
        ImGui::PopStyleColor();
    }

    ImGui::Spacing();
    bool canBuild = strlen(g_state.jarPath) > 0 && g_state.analyzed && !g_state.building;
    ImGui::BeginDisabled(!canBuild);
    if (guiBtn(g_state.building ? "Building..." : "Build", ImVec2(-1, 32), true)) startBuild();
    ImGui::EndDisabled();

    if (!g_state.error.empty() && !g_state.building) ImGui::OpenPopup("Error");
    if (g_state.done && !g_state.building) { ImGui::OpenPopup("Success"); g_state.done = false; }

    ImVec2 center = ImGui::GetMainViewport()->GetCenter();
    ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 8.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(16, 12));

    if (ImGui::BeginPopupModal("Error", 0, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1, 0.4f, 0.4f, 1));
        ImGui::Text("Build failed");
        ImGui::PopStyleColor();
        ImGui::Separator();
        ImGui::BeginChild("err", ImVec2(400, 150), true);
        ImGui::TextWrapped("%s", g_state.error.c_str());
        ImGui::EndChild();
        if (ImGui::Button("OK", ImVec2(100, 28))) { g_state.error.clear(); ImGui::CloseCurrentPopup(); }
        ImGui::SameLine();
        if (ImGui::Button("Copy", ImVec2(100, 28))) {
            if (OpenClipboard(NULL)) {
                EmptyClipboard();
                HGLOBAL hg = GlobalAlloc(GMEM_MOVEABLE, g_state.error.size() + 1);
                if (hg) { memcpy(GlobalLock(hg), g_state.error.c_str(), g_state.error.size() + 1); GlobalUnlock(hg); SetClipboardData(CF_TEXT, hg); }
                CloseClipboard();
            }
        }
        ImGui::EndPopup();
    }

    if (ImGui::BeginPopupModal("Success", 0, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::PushStyleColor(ImGuiCol_Text, colGreenH);
        ImGui::Text("DLL created!");
        ImGui::PopStyleColor();
        ImGui::Text("%s", g_state.dllPath);
        ImGui::PushStyleColor(ImGuiCol_Text, colDim);
        ImGui::Text("Hotkey: DELETE to unload");
        ImGui::PopStyleColor();
        ImGui::Spacing();
        if (ImGui::Button("OK", ImVec2(100, 28))) ImGui::CloseCurrentPopup();
        ImGui::SameLine();
        if (ImGui::Button("Open Folder", ImVec2(100, 28))) {
            std::filesystem::path p(g_state.dllPath);
            ShellExecuteA(NULL, "open", p.parent_path().string().c_str(), NULL, NULL, SW_SHOWDEFAULT);
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    ImGui::PopStyleVar(2);
    ImGui::End();
}

LRESULT CALLBACK DragDropProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam, UINT_PTR, DWORD_PTR) {
    if (msg == WM_DROPFILES) {
        HDROP hDrop = (HDROP)wParam;
        char path[MAX_PATH];
        if (DragQueryFileA(hDrop, 0, path, MAX_PATH)) {
            std::string p(path);
            if (p.size() > 4 && p.substr(p.size() - 4) == ".jar") {
                loadJar(p);
            }
        }
        DragFinish(hDrop);
        return 0;
    }
    return DefSubclassProc(hwnd, msg, wParam, lParam);
}

int WINAPI WinMain(HINSTANCE, HINSTANCE, LPSTR, int) {
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    GuiWindow wnd;
    if (!wnd.create("jar-to-dll", 360, 280)) {
        CoUninitialize();
        return 1;
    }

    g_hwnd = wnd.hwnd;
    DragAcceptFiles(g_hwnd, TRUE);
    SetWindowSubclass(g_hwnd, DragDropProc, 1, 0);

    guiStyle();
    std::string cmake;
    if (Builder::findCMake(cmake)) strncpy(g_state.cmakePath, cmake.c_str(), sizeof(g_state.cmakePath) - 1);

    while (wnd.poll()) {
        wnd.beginFrame();
        renderMain();
        wnd.endFrame();
    }

    RemoveWindowSubclass(g_hwnd, DragDropProc, 1);
    wnd.destroy();
    CoUninitialize();
    return 0;
}