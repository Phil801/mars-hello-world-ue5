// Copyright (c) 2026 Phil Burns. MIT License (see LICENSE).

#pragma once

#include "CoreMinimal.h"

namespace MarsRandom
{
	/**
	 * A fresh seed from the OS cryptographic RNG (BCryptGenRandom on Windows, FGuid::NewGuid elsewhere).
	 * Always in [1, 50,000,000] so it is never 0 ("pick one for me") and code like Seed * 31 can't overflow.
	 */
	MARSHELLOWORLD_API int32 MakeTrueRandomSeed();
}