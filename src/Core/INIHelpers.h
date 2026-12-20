#pragma once

#include <YRpp.h>
#include <Core/FPUGuard.h>
#include <cstring>

namespace FS::INI
{

	/// <summary>Null-safe wrappers around CCINIClass readers. A null pINI
	/// returns the supplied default, so callers never crash during early init.
	/// </summary>
	inline bool ReadBool(CCINIClass* pINI, const char* section, const char* key, bool def)
	{
		return pINI ? pINI->ReadBool(section, key, def) : def;
	}

	inline int ReadInt(CCINIClass* pINI, const char* section, const char* key, int def)
	{
		return pINI ? pINI->ReadInteger(section, key, def) : def;
	}

	inline double ReadDouble(CCINIClass* pINI, const char* section, const char* key, double def)
	{
		return pINI ? pINI->ReadDouble(section, key, def) : def;
	}

	inline bool ReadString(CCINIClass* pINI, const char* section, const char* key,
		const char* def, char* buffer, size_t size)
	{
		if (size > 0)
			buffer[size - 1] = '\0';
		if (pINI)
		{
			pINI->ReadString(section, key, def, buffer, size);
			return true;
		}
		if (def)
			strncpy(buffer, def, size);
		return false;
	}

	// -----------------------------------------------------------------------
	// "Any" 系列：按 Rules → RA2MD 的顺序查找，命中即返回 true。
	//
	// 为什么要这一层：单位/建筑类型小节既可能写在 rules(md).ini，也可能被
	// 地图或 RA2MD.ini 覆盖，而这两种来源是两个不同的 CCINIClass。原先这段
	// 查找逻辑在 BattleFlag 里私有实现了一份，现在收进公共库，其它模块读
	// 类型级配置时可直接复用，不必再复制五份。
	//
	// 语义要点：只做"是否存在"判断 —— 键不存在时返回 false 且【不修改 out】，
	// 让调用方决定默认值（而不是在这里写死 0）。
	// -----------------------------------------------------------------------

	inline bool ReadIntAny(const char* section, const char* key, int& out)
	{
		if (CCINIClass::INI_Rules && CCINIClass::INI_Rules->Exists(section, key))
		{
			out = CCINIClass::INI_Rules->ReadInteger(section, key, 0);
			return true;
		}
		if (CCINIClass::INI_RA2MD.Exists(section, key))
		{
			out = CCINIClass::INI_RA2MD.ReadInteger(section, key, 0);
			return true;
		}
		return false;
	}

	inline bool ReadDoubleAny(const char* section, const char* key, double& out)
	{
		// ReadDouble 内部走 strtod：Debug CRT 在非就近舍入模式下会断言，
		// 故解析期间强制 FE_TONEAREST（见 Core/FPUGuard.h）。
		if (CCINIClass::INI_Rules && CCINIClass::INI_Rules->Exists(section, key))
		{
			FS::FpuRoundNearestGuard fpuGuard;
			out = CCINIClass::INI_Rules->ReadDouble(section, key, 0.0);
			return true;
		}
		if (CCINIClass::INI_RA2MD.Exists(section, key))
		{
			FS::FpuRoundNearestGuard fpuGuard;
			out = CCINIClass::INI_RA2MD.ReadDouble(section, key, 0.0);
			return true;
		}
		return false;
	}

	inline bool ReadStringAny(const char* section, const char* key, char* buffer, size_t size)
	{
		if (CCINIClass::INI_Rules && CCINIClass::INI_Rules->Exists(section, key))
			return CCINIClass::INI_Rules->ReadString(section, key, "", buffer, size) > 0;
		if (CCINIClass::INI_RA2MD.Exists(section, key))
			return CCINIClass::INI_RA2MD.ReadString(section, key, "", buffer, size) > 0;
		return false;
	}

	inline bool ReadBoolAny(const char* section, const char* key, bool& out)
	{
		if (CCINIClass::INI_Rules && CCINIClass::INI_Rules->Exists(section, key))
		{
			out = CCINIClass::INI_Rules->ReadBool(section, key, false);
			return true;
		}
		if (CCINIClass::INI_RA2MD.Exists(section, key))
		{
			out = CCINIClass::INI_RA2MD.ReadBool(section, key, false);
			return true;
		}
		return false;
	}

	inline bool ReadColorAny(const char* section, const char* key, ColorStruct& out)
	{
		if (CCINIClass::INI_Rules && CCINIClass::INI_Rules->Exists(section, key))
		{
			out = CCINIClass::INI_Rules->ReadColor(section, key, out);
			return true;
		}
		if (CCINIClass::INI_RA2MD.Exists(section, key))
		{
			out = CCINIClass::INI_RA2MD.ReadColor(section, key, out);
			return true;
		}
		return false;
	}

} // namespace FS::INI

// Convenience macros: read an INI value directly into a member, with a default.
// Usage: FS_INI_READ_BOOL(pINI, "MySection", "MyFlag", this->MyFlag, false);
#define FS_INI_READ_BOOL(pINI, section, key, member, def) \
	(member) = FS::INI::ReadBool((pINI), (section), (key), (def))
#define FS_INI_READ_INT(pINI, section, key, member, def) \
	(member) = FS::INI::ReadInt((pINI), (section), (key), (def))
#define FS_INI_READ_DOUBLE(pINI, section, key, member, def) \
	(member) = FS::INI::ReadDouble((pINI), (section), (key), (def))
#define FS_INI_READ_STRING(pINI, section, key, buffer, size, def) \
	FS::INI::ReadString((pINI), (section), (key), (def), (buffer), (size))
