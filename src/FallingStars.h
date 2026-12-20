#pragma once

#include "FallingStars.version.h"

// The whole injection contract lives in Syringe.h:
//   - SYRINGE_HANDSHAKE      : the DLL export SyringeEx calls right after load
//   - declhost(exe, checksum): host (gamemd.exe) declaration - REQUIRED for
//                              SyringeEx to recognize this DLL for the target
//   - declhook / DEFINE_HOOK : hook declarations (.syhks00 section)
//   - REGISTERS / feature flags
// Include it explicitly here so every TU that pulls in FallingStars.h gets the
// contract directly instead of relying on YRpp.h -> YRPPCore.h -> Syringe.h.
#include <Syringe.h>

class CCINIClass;

namespace FS
{

	/// <summary>
	/// Scenario load entry: clears every module's cached game pointers, then has
	/// them read the scenario INI. Called from the hook on
	/// TriggerTypeClass::LoadFromINIList (0x7275D0, see FallingStars.cpp) - that
	/// routine runs exactly once per scenario, before any trigger executes.
	/// </summary>
	void DispatchScenarioLoad(CCINIClass* pINI);

} // namespace FS
