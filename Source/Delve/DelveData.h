#pragma once

#include "CoreMinimal.h"

#include <string>

// Reads the rules data in the project's Data folder.
namespace DelveData
{
	// The path is relative to the project folder. On failure, returns false and says why.
	bool LoadText(const TCHAR* RelativePath, std::string& OutText, FString& OutError);

	inline FString ToString(const std::string& Text)
	{
		return FString(UTF8_TO_TCHAR(Text.c_str()));
	}

	inline std::string ToStd(const FString& Text)
	{
		return std::string(TCHAR_TO_UTF8(*Text));
	}
}
