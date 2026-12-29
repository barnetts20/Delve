using UnrealBuildTool;

// The rules core: standard C++ with no engine calls, also built by Runner/CMakeLists.txt.
// Don't add Unreal modules or includes here. DelveCoreModule.cpp is the one exception.
public class DelveCore : ModuleRules
{
	public DelveCore(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.NoPCHs;
		bUseUnity = false;

		// Unreal defaults to fast math, which may reorder calculations.
		// The rules need the same numbers here as on the command line.
		FPSemantics = FPSemanticsMode.Precise;

		PrivateDependencyModuleNames.Add("Core");
	}
}
