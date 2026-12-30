#include "DelveData.h"

#include "Misc/FileHelper.h"
#include "Misc/Paths.h"

bool DelveData::LoadText(const TCHAR* RelativePath, std::string& OutText, FString& OutError)
{
	const FString Path = FPaths::ProjectDir() / RelativePath;
	FString Contents;
	if (!FFileHelper::LoadFileToString(Contents, *Path))
	{
		OutError = FString::Printf(TEXT("Can't open %s"), *Path);
		return false;
	}
	OutText = ToStd(Contents);
	return true;
}
