// Copyright (c) 2026 Phil Burns. MIT License (see LICENSE).

#include "Core/MarsRandom.h"
#include "Misc/Guid.h"

#if PLATFORM_WINDOWS
#include "Windows/AllowWindowsPlatformTypes.h"
#include <bcrypt.h>
#include "Windows/HideWindowsPlatformTypes.h"
#endif

int32 MarsRandom::MakeTrueRandomSeed()
{
	uint32 Bits = 0;
#if PLATFORM_WINDOWS
	const bool bGot = BCryptGenRandom(nullptr, reinterpret_cast<PUCHAR>(&Bits), sizeof(Bits), BCRYPT_USE_SYSTEM_PREFERRED_RNG) == 0; // STATUS_SUCCESS
#else
	const bool bGot = false;
#endif
	if (!bGot)
	{
		const FGuid G = FGuid::NewGuid();
		Bits = G.A ^ G.B ^ G.C ^ G.D;
	}
	return 1 + static_cast<int32>(Bits % 50000000u);
}