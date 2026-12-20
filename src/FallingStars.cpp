#include "FallingStars.h"

#include <YRpp.h>
#include <Core/Module.h>
#include <Core/Macro.h>    // DEFINE_HOOK / GET（场景加载钩子读 ECX）
#include <Core/Logging.h>

#include <cstdio>

// ---------------------------------------------------------------------------
// .syhks00 keep-alive entry (safety net only).
//
// Once the real entry hook below (0x7CD810 ExeRun) is compiled in, this
// placeholder is redundant, but it stays as a safety net: if someone disables
// every DEFINE_HOOK, the section still exists so SyringeEx still recognizes
// and loads the DLL. SyringeEx skips entries whose hookName is nullptr
// (SyringeDebugger.cpp, ParseHooksSection) - no breakpoint is registered.
// ---------------------------------------------------------------------------
namespace SyringeData { namespace Hooks {
	__declspec(allocate(".syhks00")) hookdecl _hk__FallingStarsKeepAlive { 0, 0, nullptr };
}; };

// Anchor so the linker does not strip the section (/OPT:REF).
extern "C" __declspec(selectany) const void* YrKeepHook_FallingStarsKeepAlive =
	&SyringeData::Hooks::_hk__FallingStarsKeepAlive;
_YR_LINKER_FORCE_INCLUDE(YrKeepHook_FallingStarsKeepAlive)

// Module instance handle (stored by DllMain, same pattern as Phobos).
static HMODULE s_hModule = nullptr;

// ---------------------------------------------------------------------------
// Boot trace - temporary diagnostic.
//
// The release build dies during injection with an execute fault on a garbage
// EIP, and FS_LOG only goes to OutputDebugString so there is no file evidence
// of how far loading got. These two markers use plain kernel32 calls (no CRT)
// so they are safe inside DllMain, and they tell us which stage is reached:
//
//   FallingStars_boot.txt gets "dllmain"  -> DLL was mapped and DllMain ran
//   FallingStars_boot.txt gets "exerun"   -> our 0x7CD810 hook was invoked
//
// No "dllmain"   => the fault happens before/inside LoadLibrary.
// "dllmain" only => the fault happens between LoadLibrary and the entry hook.
// Both           => the fault is inside the hook body.
// ---------------------------------------------------------------------------
// Absolute path next to the DLL, so the location never depends on the current
// working directory of the game process.
static char s_bootPath[MAX_PATH] = { 0 };

static void InitBootPath(HMODULE hModule)
{
	char buf[MAX_PATH] = { 0 };
	DWORD n = ::GetModuleFileNameA(hModule, buf, MAX_PATH);
	if (n == 0 || n >= MAX_PATH)
		return;
	while (n > 0 && buf[n - 1] != '\\')
		--n;
	const char* name = "FallingStars_boot.txt";
	const DWORD nameLen = 21; // strlen("FallingStars_boot.txt")
	if (n + nameLen + 1 >= MAX_PATH)
		return;
	for (DWORD i = 0; i < n; ++i)
		s_bootPath[i] = buf[i];
	for (DWORD i = 0; i < nameLen; ++i)
		s_bootPath[n + i] = name[i];
	s_bootPath[n + nameLen] = 0;
}

static void BootTrace(const char* pText, DWORD nLen)
{
	const char* pPath = s_bootPath[0] ? s_bootPath : "FallingStars_boot.txt";
	HANDLE hFile = ::CreateFileA(pPath, FILE_APPEND_DATA,
		FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS,
		FILE_ATTRIBUTE_NORMAL, nullptr);
	if (hFile == INVALID_HANDLE_VALUE)
		return;
	DWORD dwWritten = 0;
	::WriteFile(hFile, pText, nLen, &dwWritten, nullptr);
	::WriteFile(hFile, "\r\n", 2, &dwWritten, nullptr);
	::CloseHandle(hFile);
}

#define FS_BOOT_TRACE(text) BootTrace(text, static_cast<DWORD>(sizeof(text) - 1))

BOOL APIENTRY DllMain(HMODULE hModule, DWORD ul_reason_for_call, LPVOID lpReserved)
{
	if (ul_reason_for_call == DLL_PROCESS_ATTACH)
	{
		s_hModule = hModule;
		InitBootPath(hModule);
		FS_BOOT_TRACE("dllmain");
	}
	return TRUE;
}

// ---------------------------------------------------------------------------
// Entry hook - the SAME address Phobos uses (see Phobos.cpp:
// DEFINE_HOOK(0x7CD810, ExeRun, 0x9)). It is the game's main-run entry and
// fires once at startup, so module initialization (banner + debug popup)
// happens here, exactly like Phobos::ExeRun().
//
// This is what makes injection "just work" like Phobos: Syringe registers the
// breakpoint from the .syhks00 section, and as soon as the game executes
// 0x7CD810 the loader loads FallingStars.dll and calls this function. No
// --handshakes flag is required.
// ---------------------------------------------------------------------------
DEFINE_HOOK(0x7CD810, FallingStars_ExeRun, 0x9)
{
	FS_BOOT_TRACE("exerun");
	static bool s_bInitialized = false;
	if (!s_bInitialized)
	{
		s_bInitialized = true;
		FS_LOG("[FallingStars] v%d.%d.%d (commit %s, branch %s) injected. %zu module(s) registered.\n",
			FALLINGSTARS_VERSION_MAJOR,
			FALLINGSTARS_VERSION_MINOR,
			FALLINGSTARS_VERSION_PATCH,
			FALLINGSTARS_GIT_COMMIT,
			FALLINGSTARS_GIT_BRANCH,
			FS::ModuleRegistry::Count());
		FS::ModuleRegistry::OnLoadAll();
	}
	return 0; // execute the stolen 9 bytes, then continue the original flow
}

// ---------------------------------------------------------------------------
// Optional handshake - only called when Syringe runs with --handshakes.
// Kept for compatibility; not required for injection (the ExeRun hook above
// is the primary path, same as Phobos). OnLoadAll() is idempotent, so module
// init still runs exactly once even if both this and ExeRun fire.
// ---------------------------------------------------------------------------
SYRINGE_HANDSHAKE(pInfo)
{
	pInfo->cbSize = sizeof(SyringeHandshakeInfo);
	FS::ModuleRegistry::OnLoadAll();
	return S_OK;
}

namespace FS
{

	void DispatchScenarioLoad(CCINIClass* pINI)
	{
		// 两遍式：先让所有模块丢掉上一局缓存的对象指针，再统一读本局 INI。
		// 顺序不能反 —— 反了就会在"已清空的表"里读到半个场景的状态。
		ModuleRegistry::ClearAll();
		ModuleRegistry::LoadScenarioAll(pINI);
	}

} // namespace FS

// ---------------------------------------------------------------------------
// Scenario load hook - TriggerTypeClass::LoadFromINIList (0x7275D0)
//
// 这里曾经由 UnitCounter 代管：它一个文件里手工调用 8 个模块的 ClearAll()
// 加 2 个 LoadFromINI()，于是任何新模块都得改 UnitCounter。
// 现在生命周期交给 ModuleRegistry，本钩子只做一次分发，与具体功能无关。
//
// size=0x6：此处 prologue 为 `51`(push ecx, 1B) + `A1 C8 58 7F 00`
// (mov eax,[0x007F58C8], 5B)，共 6 字节完整指令；0x5 会切断 mov 导致
// SyringeEx 跳板错位（拼出 mov eax,[0xE97F58C8]）→ 读图即崩。
//
// 该函数为 __fastcall：入口 ECX = 地图 CCINIClass*（见 0x7275D8 `mov ebp, ecx`）。
// 选此地址原本的理由仍然成立：它每局必执行一次、且不与 Phobos 的
// 0x6870D7 钩子冲突（0x6870D2 实测不触发）。
// ---------------------------------------------------------------------------
DEFINE_HOOK(0x7275D0, FallingStars_ScenarioLoad, 0x6)
{
	GET(CCINIClass*, pINI, ECX);   // 地图 INI
	FS::DispatchScenarioLoad(pINI);
	return 0;
}

// ---------------------------------------------------------------------------
// Save-game load hook - ScenarioClass 读 .sav 的入口 (0x683613)
//
// 读档不走上面的 0x7275D0：反汇编 0x599A1D 处是
//     cmp [ebp+arg_0], bl / jnz loc_599B1D
// arg_0 != 0（读档）时直接跳到 0x599B1D → call sub_683610 读 .sav 二进制，
// 完全跳过 TriggerTypeClass::LoadFromINIList。也就是说：
//
//   · 读档时模块的 OnScenarioClear 从来不会执行；
//   · 上一局缓存的 TechnoClass* / TActionClass* / HouseClass* 全部悬空，
//     但各模块的登记表还留着 —— 任何按指针索引的功能都会踩到已释放对象。
//
// 这里在读档入口补一次 ModuleRegistry::ClearAll()，让「新场景」与「读档」
// 共用同一条清理路径。清空只动 DLL 自己的表、不碰游戏对象，在读取 .sav
// 之前调用是安全的（此时旧场景对象仍然完整，只是我们不再引用它们）。
//
// size=0x5：0x683613 处是 `B8 BB 02 00 00`(mov eax, 2BBh) 一条完整指令，
// 跳回 0x683618；被覆盖的 mov 由钩子重放。
// ---------------------------------------------------------------------------
DEFINE_HOOK(0x683613, FallingStars_SaveGameLoad, 0x5)
{
	FS_LOG("[FallingStars] Save game load detected (0x683613) - clearing module caches.\n");
	FS::ModuleRegistry::ClearAll();
	R->EAX(0x2BB);   // 重放被覆盖的 mov eax, 2BBh
	return 0;
}
