// Copyright (c) 2026 Phil Burns. MIT License (see LICENSE).

using UnrealBuildTool;

public class MarsHelloWorld : ModuleRules
{
	public MarsHelloWorld(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
		bUseUnity = false; // local fix: MarsMusicActor.cpp and MarsVoiceLibrary.cpp both define ReadU32/ReadU16

		// Lets us write #include "Combat/CombatantCharacter.h" from anywhere in the module
		// (same trick as tomlooman/ActionRoguelike).
		PublicIncludePaths.Add(ModuleDirectory);

		PublicDependencyModuleNames.AddRange(new string[]
		{
			"Core",
			"CoreUObject",
			"Engine",
			"InputCore",
			"EnhancedInput",
			"GameplayTags",
			"AIModule",
			"DeveloperSettings",
			"ProceduralMeshComponent",
			"Landscape"
		});

		PrivateDependencyModuleNames.AddRange(new string[]
		{
			"Slate",
			"SlateCore",
			"UMG"
		});

		if (Target.Platform == UnrealTargetPlatform.Win64)
		{
			// MarsRandom::MakeTrueRandomSeed uses BCryptGenRandom.
			PublicSystemLibraries.Add("Bcrypt.lib");
		}

		if (Target.bBuildEditor)
		{
			// UMarsArenaBuilder registers the moon material instances it creates.
			PrivateDependencyModuleNames.Add("AssetRegistry");
		}
	}
}
