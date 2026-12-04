#define WIN32_LEAN_AND_MEAN
#define NOMINMAX

#include <windows.h>
#include <tlhelp32.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace Offsets {
    inline constexpr uintptr_t kFakeDataModel = 0x69BB388;
    inline constexpr uintptr_t kVisualEnginePointer = 0x0;

    inline constexpr uintptr_t kFakeDataModelToDataModel = 0x40;
    inline constexpr uintptr_t kDataModelWorkspace = 0x168;
    inline constexpr uintptr_t kDataModelGameLoaded = 0x588;
    inline constexpr uintptr_t kDataModelToRenderView = 0x1B8;
    inline constexpr uintptr_t kVisualEngineViewMatrix = 0x1B0;
    inline constexpr uintptr_t kVisualEngineDimensions = 0xB10;

    inline constexpr uintptr_t kInstanceName = 0x68;
    inline constexpr uintptr_t kInstanceParent = 0x60;
    inline constexpr uintptr_t kInstanceNameContainer = 0x68;
    inline constexpr uintptr_t kInstanceClassDesc = 0x18;
    inline constexpr uintptr_t kClassDescName = 0x8;
    inline constexpr uintptr_t kInstanceChildrenStart = 0x70;
    inline constexpr uintptr_t kInstanceChildrenEnd = 0x8;

    inline constexpr uintptr_t kWorkspaceCurrentCamera = 0x4A0;
    inline constexpr uintptr_t kCameraPosition = 0xE4;
    inline constexpr uintptr_t kCameraRotation = 0xC0;
    inline constexpr uintptr_t kCameraFieldOfView = 0x128;
    inline constexpr uintptr_t kCameraViewportSize = 0x2C4;
    inline constexpr uintptr_t kCameraViewMatrix = 0x1B0;

    inline constexpr uintptr_t kLocalPlayer = 0x118;
    inline constexpr uintptr_t kPlayerCharacter = 0x2A0;
    inline constexpr uintptr_t kPlayerTeam = 0x2E0;
    inline constexpr uintptr_t kHumanoidHealth = 0x184;
    inline constexpr uintptr_t kHumanoidMaxHealth = 0x19C;
    inline constexpr uintptr_t kHumanoidWalkSpeed = 0x1C4;
    inline constexpr uintptr_t kHumanoidWalkSpeedCheck = 0x39C;
    inline constexpr uintptr_t kHumanoidJumpPower = 0x198;
    inline constexpr uintptr_t kHumanoidRootPart = 0x460;
    inline constexpr uintptr_t kBasePartPrimitive = 0x178;
    inline constexpr uintptr_t kPrimitivePosition = 0xD4;
    inline constexpr uintptr_t kPrimitiveRotation = 0xB0;
    inline constexpr uintptr_t kPrimitiveSize = 0x1C4;
}

namespace Mem {
    inline bool IsAligned(uintptr_t addr, uintptr_t align = 8) {
        return addr >= 0x10000ULL && addr <= 0x7FFFFFFFFFFFULL && (addr % align) == 0;
    }

    template <typename T>
    inline bool Read(HANDLE hProc, uintptr_t addr, T& out) {
        if (!hProc || !IsAligned(addr, 1)) return false;
        SIZE_T bytesRead = 0;
        return ReadProcessMemory(hProc, reinterpret_cast<LPCVOID>(addr), &out, sizeof(T), &bytesRead) &&
               bytesRead == sizeof(T);
    }

    template <typename T>
    inline T ReadOr(HANDLE hProc, uintptr_t addr, T fallback) {
        T val{};
        return Read<T>(hProc, addr, val) ? val : fallback;
    }

    inline uintptr_t ReadPtr(HANDLE hProc, uintptr_t addr) {
        uintptr_t p = 0;
        return Read<uintptr_t>(hProc, addr, p) ? p : 0;
    }

    inline std::string ReadString(HANDLE hProc, uintptr_t strAddr, size_t maxLen = 128) {
        if (!IsAligned(strAddr)) return {};
        // Support inline char buffer or std::string heap pointer layout
        char raw[256]{};
        SIZE_T br = 0;
        if (!ReadProcessMemory(hProc, reinterpret_cast<LPCVOID>(strAddr), raw, std::min<size_t>(sizeof(raw) - 1, maxLen), &br) || br == 0) {
            return {};
        }

        // Check if first 8 bytes look like a heap pointer to text
        uintptr_t maybePtr = 0;
        std::memcpy(&maybePtr, raw, sizeof(maybePtr));
        if (IsAligned(maybePtr)) {
            char heapBuf[256]{};
            SIZE_T hbr = 0;
            if (ReadProcessMemory(hProc, reinterpret_cast<LPCVOID>(maybePtr), heapBuf, sizeof(heapBuf) - 1, &hbr) && hbr > 0) {
                heapBuf[sizeof(heapBuf) - 1] = '\0';
                size_t len = strnlen(heapBuf, sizeof(heapBuf) - 1);
                if (len > 0 && len < 128) {
                    bool printable = true;
                    for (size_t i = 0; i < len; ++i) {
                        unsigned char c = static_cast<unsigned char>(heapBuf[i]);
                        if (c < 0x20 || c > 0x7E) { printable = false; break; }
                    }
                    if (printable) return std::string(heapBuf, len);
                }
            }
        }

        raw[sizeof(raw) - 1] = '\0';
        size_t len = strnlen(raw, sizeof(raw) - 1);
        std::string out;
        out.reserve(len);
        for (size_t i = 0; i < len; ++i) {
            unsigned char c = static_cast<unsigned char>(raw[i]);
            if (c >= 0x20 && c <= 0x7E) out.push_back(static_cast<char>(c));
            else break;
        }
        return out;
    }

    inline std::string ReadRobloxString(HANDLE hProc, uintptr_t fieldAddr) {
        if (!IsAligned(fieldAddr)) return {};
        // Roblox strings often point to a heap buffer directly, or have a 16-byte SSO / length+ptr struct
        std::string direct = ReadString(hProc, fieldAddr, 128);
        if (!direct.empty()) return direct;

        uintptr_t ptr = ReadPtr(hProc, fieldAddr);
        if (IsAligned(ptr)) {
            std::string viaPtr = ReadString(hProc, ptr, 128);
            if (!viaPtr.empty()) return viaPtr;
        }
        return {};
    }
}

namespace Proc {
    inline DWORD FindProcessId(const wchar_t* procName) {
        HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        if (snap == INVALID_HANDLE_VALUE) return 0;

        PROCESSENTRY32W pe{};
        pe.dwSize = sizeof(pe);
        DWORD pid = 0;
        if (Process32FirstW(snap, &pe)) {
            do {
                if (_wcsicmp(pe.szExeFile, procName) == 0) {
                    pid = pe.th32ProcessID;
                    break;
                }
            } while (Process32NextW(snap, &pe));
        }
        CloseHandle(snap);
        return pid;
    }

    inline uintptr_t GetModuleBase(DWORD pid, const wchar_t* modName) {
        HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
        if (snap == INVALID_HANDLE_VALUE) return 0;

        MODULEENTRY32W me{};
        me.dwSize = sizeof(me);
        uintptr_t base = 0;
        if (Module32FirstW(snap, &me)) {
            do {
                if (_wcsicmp(me.szModule, modName) == 0) {
                    base = reinterpret_cast<uintptr_t>(me.modBaseAddr);
                    break;
                }
            } while (Module32NextW(snap, &me));
        }
        CloseHandle(snap);
        return base;
    }
}

namespace Inst {
    inline std::string GetName(HANDLE hProc, uintptr_t inst) {
        if (!Mem::IsAligned(inst)) return {};
        uintptr_t nameField = Mem::ReadPtr(hProc, inst + Offsets::kInstanceName);
        if (Mem::IsAligned(nameField)) {
            std::string s = Mem::ReadRobloxString(hProc, nameField);
            if (!s.empty()) return s;
        }
        return Mem::ReadRobloxString(hProc, inst + Offsets::kInstanceName);
    }

    inline std::string GetClassName(HANDLE hProc, uintptr_t inst) {
        if (!Mem::IsAligned(inst)) return {};
        uintptr_t classDesc = Mem::ReadPtr(hProc, inst + Offsets::kInstanceClassDesc);
        if (!Mem::IsAligned(classDesc)) return {};
        uintptr_t clsNamePtr = Mem::ReadPtr(hProc, classDesc + Offsets::kClassDescName);
        if (!Mem::IsAligned(clsNamePtr)) return {};
        return Mem::ReadRobloxString(hProc, clsNamePtr);
    }

    inline std::vector<uintptr_t> GetChildren(HANDLE hProc, uintptr_t inst, size_t maxCount = 512) {
        std::vector<uintptr_t> out;
        if (!Mem::IsAligned(inst)) return out;

        uintptr_t childBlock = Mem::ReadPtr(hProc, inst + Offsets::kInstanceChildrenStart);
        if (!Mem::IsAligned(childBlock)) return out;

        uintptr_t beginPtr = Mem::ReadPtr(hProc, childBlock);
        uintptr_t endPtr = Mem::ReadPtr(hProc, childBlock + Offsets::kInstanceChildrenEnd);

        if (!Mem::IsAligned(beginPtr) || !Mem::IsAligned(endPtr) || endPtr <= beginPtr) {
            return out;
        }

        const size_t totalBytes = static_cast<size_t>(endPtr - beginPtr);
        const size_t count = std::min(maxCount, totalBytes / sizeof(uintptr_t));
        out.reserve(count);

        for (size_t i = 0; i < count; ++i) {
            uintptr_t child = Mem::ReadPtr(hProc, beginPtr + i * sizeof(uintptr_t));
            if (Mem::IsAligned(child) && child != inst) {
                out.push_back(child);
            }
        }
        return out;
    }

    inline uintptr_t FindFirstChildByName(HANDLE hProc, uintptr_t parent, const std::string& targetName) {
        for (uintptr_t c : GetChildren(hProc, parent, 512)) {
            if (GetName(hProc, c) == targetName) return c;
        }
        return 0;
    }

    inline uintptr_t FindFirstChildByClass(HANDLE hProc, uintptr_t parent, const std::string& targetClass) {
        for (uintptr_t c : GetChildren(hProc, parent, 512)) {
            if (GetClassName(hProc, c) == targetClass) return c;
        }
        return 0;
    }
}

static std::string Hex(uint64_t v) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "0x%llx", static_cast<unsigned long long>(v));
    return buf;
}

static void WriteOffsetsFiles(const fs::path& outDir, uintptr_t base, uintptr_t rawFake, uintptr_t dm, uintptr_t ws, uintptr_t players, uintptr_t cam) {
    // Offsets.hpp
    {
        std::ofstream hpp(outDir / "Offsets.hpp");
        hpp << "#pragma once\n#include <cstdint>\n\nnamespace RobloxExternal::Offsets {\n";
        hpp << "    inline constexpr uintptr_t kFakeDataModel = " << Hex(Offsets::kFakeDataModel) << ";\n";
        hpp << "    inline constexpr uintptr_t kVisualEnginePointer = " << Hex(Offsets::kVisualEnginePointer) << ";\n";
        hpp << "    inline constexpr uintptr_t kFakeDataModelToDataModel = " << Hex(Offsets::kFakeDataModelToDataModel) << ";\n";
        hpp << "    inline constexpr uintptr_t kDataModelWorkspace = " << Hex(Offsets::kDataModelWorkspace) << ";\n";
        hpp << "    inline constexpr uintptr_t kDataModelGameLoaded = " << Hex(Offsets::kDataModelGameLoaded) << ";\n";
        hpp << "    inline constexpr uintptr_t kDataModelToRenderView = " << Hex(Offsets::kDataModelToRenderView) << ";\n";
        hpp << "    inline constexpr uintptr_t kVisualEngineViewMatrix = " << Hex(Offsets::kVisualEngineViewMatrix) << ";\n";
        hpp << "    inline constexpr uintptr_t kVisualEngineDimensions = " << Hex(Offsets::kVisualEngineDimensions) << ";\n";
        hpp << "    inline constexpr uintptr_t kInstanceName = " << Hex(Offsets::kInstanceName) << ";\n";
        hpp << "    inline constexpr uintptr_t kInstanceParent = " << Hex(Offsets::kInstanceParent) << ";\n";
        hpp << "    inline constexpr uintptr_t kInstanceNameContainer = " << Hex(Offsets::kInstanceNameContainer) << ";\n";
        hpp << "    inline constexpr uintptr_t kInstanceClassDesc = " << Hex(Offsets::kInstanceClassDesc) << ";\n";
        hpp << "    inline constexpr uintptr_t kClassDescName = " << Hex(Offsets::kClassDescName) << ";\n";
        hpp << "    inline constexpr uintptr_t kInstanceChildrenStart = " << Hex(Offsets::kInstanceChildrenStart) << ";\n";
        hpp << "    inline constexpr uintptr_t kInstanceChildrenEnd = " << Hex(Offsets::kInstanceChildrenEnd) << ";\n";
        hpp << "    inline constexpr uintptr_t kWorkspaceCurrentCamera = " << Hex(Offsets::kWorkspaceCurrentCamera) << ";\n";
        hpp << "    inline constexpr uintptr_t kCameraPosition = " << Hex(Offsets::kCameraPosition) << ";\n";
        hpp << "    inline constexpr uintptr_t kCameraRotation = " << Hex(Offsets::kCameraRotation) << ";\n";
        hpp << "    inline constexpr uintptr_t kCameraFieldOfView = " << Hex(Offsets::kCameraFieldOfView) << ";\n";
        hpp << "    inline constexpr uintptr_t kCameraViewportSize = " << Hex(Offsets::kCameraViewportSize) << ";\n";
        hpp << "    inline constexpr uintptr_t kCameraViewMatrix = " << Hex(Offsets::kCameraViewMatrix) << ";\n";
        hpp << "    inline constexpr uintptr_t kLocalPlayer = " << Hex(Offsets::kLocalPlayer) << ";\n";
        hpp << "    inline constexpr uintptr_t kPlayerCharacter = " << Hex(Offsets::kPlayerCharacter) << ";\n";
        hpp << "    inline constexpr uintptr_t kPlayerTeam = " << Hex(Offsets::kPlayerTeam) << ";\n";
        hpp << "    inline constexpr uintptr_t kHumanoidHealth = " << Hex(Offsets::kHumanoidHealth) << ";\n";
        hpp << "    inline constexpr uintptr_t kHumanoidMaxHealth = " << Hex(Offsets::kHumanoidMaxHealth) << ";\n";
        hpp << "    inline constexpr uintptr_t kHumanoidWalkSpeed = " << Hex(Offsets::kHumanoidWalkSpeed) << ";\n";
        hpp << "    inline constexpr uintptr_t kHumanoidWalkSpeedCheck = " << Hex(Offsets::kHumanoidWalkSpeedCheck) << ";\n";
        hpp << "    inline constexpr uintptr_t kHumanoidJumpPower = " << Hex(Offsets::kHumanoidJumpPower) << ";\n";
        hpp << "    inline constexpr uintptr_t kHumanoidRootPart = " << Hex(Offsets::kHumanoidRootPart) << ";\n";
        hpp << "    inline constexpr uintptr_t kBasePartPrimitive = " << Hex(Offsets::kBasePartPrimitive) << ";\n";
        hpp << "    inline constexpr uintptr_t kPrimitivePosition = " << Hex(Offsets::kPrimitivePosition) << ";\n";
        hpp << "    inline constexpr uintptr_t kPrimitiveRotation = " << Hex(Offsets::kPrimitiveRotation) << ";\n";
        hpp << "    inline constexpr uintptr_t kPrimitiveSize = " << Hex(Offsets::kPrimitiveSize) << ";\n";
        hpp << "}\n";
    }

    // offsets.json
    {
        std::ofstream j(outDir / "offsets.json");
        j << "{\n";
        j << "  \"moduleBase\": \"" << Hex(base) << "\",\n";
        j << "  \"fakeDataModel\": \"" << Hex(rawFake) << "\",\n";
        j << "  \"dataModel\": \"" << Hex(dm) << "\",\n";
        j << "  \"workspace\": \"" << Hex(ws) << "\",\n";
        j << "  \"players\": \"" << Hex(players) << "\",\n";
        j << "  \"camera\": \"" << Hex(cam) << "\",\n";
        j << "  \"kFakeDataModel\": \"" << Hex(Offsets::kFakeDataModel) << "\",\n";
        j << "  \"kFakeDataModelToDataModel\": \"" << Hex(Offsets::kFakeDataModelToDataModel) << "\",\n";
        j << "  \"kDataModelWorkspace\": \"" << Hex(Offsets::kDataModelWorkspace) << "\",\n";
        j << "  \"kWorkspaceCurrentCamera\": \"" << Hex(Offsets::kWorkspaceCurrentCamera) << "\",\n";
        j << "  \"kLocalPlayer\": \"" << Hex(Offsets::kLocalPlayer) << "\",\n";
        j << "  \"kPlayerCharacter\": \"" << Hex(Offsets::kPlayerCharacter) << "\",\n";
        j << "  \"kPlayerTeam\": \"" << Hex(Offsets::kPlayerTeam) << "\",\n";
        j << "  \"kBasePartPrimitive\": \"" << Hex(Offsets::kBasePartPrimitive) << "\",\n";
        j << "  \"kPrimitivePosition\": \"" << Hex(Offsets::kPrimitivePosition) << "\"\n";
        j << "}\n";
    }
}

int main() {
    const DWORD pid = Proc::FindProcessId(L"RobloxPlayerBeta.exe");
    if (!pid) {
        std::cerr << "RobloxPlayerBeta.exe not running.\n";
        return 1;
    }

    const uintptr_t base = Proc::GetModuleBase(pid, L"RobloxPlayerBeta.exe");
    HANDLE hProc = OpenProcess(PROCESS_VM_READ | PROCESS_QUERY_INFORMATION, FALSE, pid);
    if (!hProc) {
        std::cerr << "OpenProcess failed: " << GetLastError() << "\n";
        return 1;
    }

    fs::path outDir = fs::current_path() / "dump_out";
    fs::create_directories(outDir);

    const uintptr_t rawFake = Mem::ReadPtr(hProc, base + Offsets::kFakeDataModel);
    uintptr_t dm = Mem::ReadPtr(hProc, rawFake + Offsets::kFakeDataModelToDataModel);
    if (!Mem::IsAligned(dm)) dm = rawFake;

    const uintptr_t ws = Mem::IsAligned(dm) ? Mem::ReadPtr(hProc, dm + Offsets::kDataModelWorkspace) : 0;
    const uintptr_t players = Mem::IsAligned(dm) ? Inst::FindFirstChildByClass(hProc, dm, "Players") : 0;
    const uintptr_t cam = Mem::IsAligned(ws) ? Mem::ReadPtr(hProc, ws + Offsets::kWorkspaceCurrentCamera) : 0;

    // 1. dump_report.txt
    {
        std::ofstream f(outDir / "dump_report.txt");
        f << "PID: " << pid << "\n";
        f << "Base: " << Hex(base) << "\n";
        f << "RawFakeDM: " << Hex(rawFake) << "\n";
        f << "DataModel: " << Hex(dm) << " (class=" << Inst::GetClassName(hProc, dm) << ", name=" << Inst::GetName(hProc, dm) << ")\n";
        f << "Workspace: " << Hex(ws) << " (class=" << Inst::GetClassName(hProc, ws) << ", name=" << Inst::GetName(hProc, ws) << ")\n";
        f << "Players: " << Hex(players) << " (class=" << Inst::GetClassName(hProc, players) << ", name=" << Inst::GetName(hProc, players) << ")\n";
        f << "Camera: " << Hex(cam) << " (class=" << Inst::GetClassName(hProc, cam) << ", name=" << Inst::GetName(hProc, cam) << ")\n";
    }

    // 2. services_scan.txt
    {
        std::ofstream f(outDir / "services_scan.txt");
        auto dmKids = Inst::GetChildren(hProc, dm, 256);
        f << "DataModel children (" << dmKids.size() << "):\n";
        for (size_t i = 0; i < dmKids.size(); ++i) {
            f << "  [" << i << "] ptr=" << Hex(dmKids[i])
              << " cls=" << Inst::GetClassName(hProc, dmKids[i])
              << " name=" << Inst::GetName(hProc, dmKids[i]) << "\n";
        }
    }

    // 3. children_probe.txt
    {
        std::ofstream f(outDir / "children_probe.txt");
        auto wsKids = Inst::GetChildren(hProc, ws, 512);
        f << "Workspace children (" << wsKids.size() << "):\n";
        for (size_t i = 0; i < wsKids.size(); ++i) {
            f << "  [" << i << "] ptr=" << Hex(wsKids[i])
              << " cls=" << Inst::GetClassName(hProc, wsKids[i])
              << " name=" << Inst::GetName(hProc, wsKids[i]) << "\n";
        }
    }

    // 4. detail_probe.txt
    {
        std::ofstream f(outDir / "detail_probe.txt");
        for (const auto& item : { std::pair<std::string, uintptr_t>{"DM", dm}, {"WS", ws}, {"Players", players}, {"Cam", cam} }) {
            f << "=== " << item.first << " (" << Hex(item.second) << ") ===\n";
            if (!Mem::IsAligned(item.second)) { f << "  <invalid>\n"; continue; }
            for (uintptr_t off = 0x0; off <= 0x200; off += 8) {
                uintptr_t val = Mem::ReadPtr(hProc, item.second + off);
                if (Mem::IsAligned(val)) {
                    f << "  +0x" << std::hex << off << std::dec << " -> " << Hex(val)
                      << " (cls=" << Inst::GetClassName(hProc, val)
                      << ", name=" << Inst::GetName(hProc, val) << ")\n";
                }
            }
        }
    }

    // 5. matrix_scan.txt & 6. camera_probe.txt & 7. camera_floats.txt
    {
        std::ofstream fMat(outDir / "matrix_scan.txt");
        std::ofstream fCamP(outDir / "camera_probe.txt");
        std::ofstream fCamF(outDir / "camera_floats.txt");

        if (Mem::IsAligned(cam)) {
            fCamP << "Camera: " << Hex(cam) << "\n";
            for (uintptr_t off = 0x0; off <= 0x350; off += 4) {
                float fl = Mem::ReadOr<float>(hProc, cam + off, NAN);
                if (std::isfinite(fl) && std::abs(fl) > 0.0001f && std::abs(fl) < 100000.0f) {
                    fCamF << "+0x" << std::hex << off << std::dec << " : " << fl << "\n";
                }
                if ((off % 8) == 0) {
                    uintptr_t ptr = Mem::ReadPtr(hProc, cam + off);
                    if (Mem::IsAligned(ptr)) {
                        fCamP << "+0x" << std::hex << off << std::dec << " -> " << Hex(ptr)
                              << " (cls=" << Inst::GetClassName(hProc, ptr)
                              << ", name=" << Inst::GetName(hProc, ptr) << ")\n";
                    }
                }
            }

            for (uintptr_t off = 0x80; off <= 0x300; off += 4) {
                std::array<float, 16> m{};
                if (Mem::Read(hProc, cam + off, m)) {
                    int finiteCnt = 0;
                    for (float v : m) if (std::isfinite(v) && std::abs(v) < 10000.0f) finiteCnt++;
                    if (finiteCnt >= 14) {
                        fMat << "Candidate 4x4 at cam+0x" << std::hex << off << std::dec << ":\n";
                        for (int r = 0; r < 4; ++r) {
                            fMat << "  ";
                            for (int c = 0; c < 4; ++c) fMat << std::setw(10) << std::setprecision(4) << m[r * 4 + c] << " ";
                            fMat << "\n";
                        }
                    }
                }
            }
        }
    }

    // 8. live_cam_rot.txt (10 samples over ~1s)
    {
        std::ofstream f(outDir / "live_cam_rot.txt");
        for (int s = 0; s < 10; ++s) {
            std::array<float, 3> pos{};
            std::array<float, 9> rot{};
            Mem::Read(hProc, cam + Offsets::kCameraPosition, pos);
            Mem::Read(hProc, cam + Offsets::kCameraRotation, rot);
            f << "Sample " << s << " pos=(" << pos[0] << ", " << pos[1] << ", " << pos[2] << ") rot=[";
            for (int i = 0; i < 9; ++i) f << rot[i] << (i + 1 < 9 ? ", " : "");
            f << "]\n";
            Sleep(100);
        }
    }

    // 9. players_probe.txt & 10. player1_probe.txt
    {
        std::ofstream fAll(outDir / "players_probe.txt");
        std::ofstream fP1(outDir / "player1_probe.txt");

        uintptr_t localPlr = Mem::IsAligned(players) ? Mem::ReadPtr(hProc, players + Offsets::kLocalPlayer) : 0;
        fAll << "PlayersService: " << Hex(players) << " | LocalPlayer: " << Hex(localPlr) << "\n";

        auto pKids = Inst::GetChildren(hProc, players, 128);
        for (size_t i = 0; i < pKids.size(); ++i) {
            uintptr_t p = pKids[i];
            uintptr_t chr = Mem::ReadPtr(hProc, p + Offsets::kPlayerCharacter);
            uintptr_t tm = Mem::ReadPtr(hProc, p + Offsets::kPlayerTeam);
            fAll << "[" << i << "] ptr=" << Hex(p)
                 << " name=" << Inst::GetName(hProc, p)
                 << " cls=" << Inst::GetClassName(hProc, p)
                 << " char=" << Hex(chr)
                 << " team=" << Hex(tm) << "\n";

            if (i == 0) {
                fP1 << "Player[0]: " << Hex(p) << " name=" << Inst::GetName(hProc, p) << "\n";
                for (uintptr_t off = 0x0; off <= 0x450; off += 8) {
                    uintptr_t val = Mem::ReadPtr(hProc, p + off);
                    if (Mem::IsAligned(val)) {
                        fP1 << "  +0x" << std::hex << off << std::dec << " -> " << Hex(val)
                            << " (cls=" << Inst::GetClassName(hProc, val)
                            << ", name=" << Inst::GetName(hProc, val) << ")\n";
                    }
                }
            }
        }
    }

    // 11. ws_parts_probe.txt & 12. ws_debug.txt
    {
        std::ofstream fParts(outDir / "ws_parts_probe.txt");
        std::ofstream fDbg(outDir / "ws_debug.txt");

        auto wsKids = Inst::GetChildren(hProc, ws, 512);
        for (size_t i = 0; i < wsKids.size(); ++i) {
            uintptr_t child = wsKids[i];
            std::string cls = Inst::GetClassName(hProc, child);
            std::string nm = Inst::GetName(hProc, child);
            fDbg << "[" << i << "] " << Hex(child) << " cls=\"" << cls << "\" name=\"" << nm << "\"\n";

            if (cls == "Model" || cls == "Folder") {
                auto sub = Inst::GetChildren(hProc, child, 64);
                for (uintptr_t s : sub) {
                    std::string sCls = Inst::GetClassName(hProc, s);
                    std::string sNm = Inst::GetName(hProc, s);
                    if (sCls == "Humanoid" || sNm == "HumanoidRootPart" || sNm == "Head" || sCls == "Part" || sCls == "MeshPart") {
                        uintptr_t prim = Mem::ReadPtr(hProc, s + Offsets::kBasePartPrimitive);
                        std::array<float, 3> pos{};
                        bool posOk = Mem::IsAligned(prim) && Mem::Read(hProc, prim + Offsets::kPrimitivePosition, pos);
                        fParts << "Model/Folder \"" << nm << "\" (" << Hex(child) << ") -> child \"" << sNm
                               << "\" [" << sCls << "] prim=" << Hex(prim)
                               << (posOk ? (" pos=(" + std::to_string(pos[0]) + "," + std::to_string(pos[1]) + "," + std::to_string(pos[2]) + ")") : " pos=<n/a>")
                               << "\n";
                    }
                }
            }
        }
    }

    WriteOffsetsFiles(outDir, base, rawFake, dm, ws, players, cam);

    CloseHandle(hProc);
    std::cout << "Dump complete -> " << outDir.string() << "\n";
    return 0;
}
