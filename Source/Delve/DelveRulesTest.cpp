#include "CoreMinimal.h"
#include "Misc/AutomationTest.h"

#include "DelveCore/SelfTest.h"

#if WITH_DEV_AUTOMATION_TESTS

// Runs the same tests as "delve test" on the command line.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDelveRulesTest, "Delve.Rules",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FDelveRulesTest::RunTest(const FString& Parameters)
{
	for (const delve::SelfTestResult& Result : delve::RunSelfTests())
	{
		AddInfo(UTF8_TO_TCHAR(Result.name.c_str()));
		for (const std::string& Failure : Result.failures)
		{
			AddError(FString::Printf(TEXT("%s: %s"), UTF8_TO_TCHAR(Result.name.c_str()), UTF8_TO_TCHAR(Failure.c_str())));
		}
	}
	return !HasAnyErrors();
}

#endif
