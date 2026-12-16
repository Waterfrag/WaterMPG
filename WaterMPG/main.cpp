#include "WMPGApplication.h"
#include "WMPGMatchTest.h"
#include "WMPGSelfTest.h"

int WMPGRunPostMortemTest(const std::wstring& commandLine);
#include "WMPGMonteCarloLineupOptimizer.h"

#include <fstream>
#include <Windows.h>
#include <shellapi.h>

#include <string>
#ifdef _DEBUG
#include <Windows.h>
#include <cstdio>
#endif

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR commandLine, int)
	{
	// --mercatotest : memes arguments que --selftest, puis comparaison du terrain simule (sims=N journees=N).
	if (commandLine != nullptr && (std::wstring(commandLine).find(L"--selftest") != std::wstring::npos
		|| std::wstring(commandLine).find(L"--mercatotest") != std::wstring::npos))
		return WMPGRunSelfTest(GetCommandLineW());

	if (commandLine != nullptr && std::wstring(commandLine).find(L"--modeltest") != std::wstring::npos)
		return WMPGRunModelTest(GetCommandLineW());

	if (commandLine != nullptr && std::wstring(commandLine).find(L"--matchtest") != std::wstring::npos)
		return WMPGRunMatchTest(GetCommandLineW());

	// --postmortem <sortie> <code ligue> [equipe] [sansbonus] : analyse post mortem en texte.
	if (commandLine != nullptr && std::wstring(commandLine).find(L"--postmortem") != std::wstring::npos)
		return WMPGRunPostMortemTest(GetCommandLineW());

	// --clubtest <fichier> : cout d'une paire de titulaires du meme club.
	if (commandLine != nullptr && std::wstring(commandLine).find(L"--clubtest") != std::wstring::npos)
		{
		int count = 0;
		LPWSTR* arguments = CommandLineToArgvW(GetCommandLineW(), &count);
		const std::wstring output = count > 2 ? arguments[2] : L"WaterMPG_clubtest.txt";
		const int scenarios = count > 3 ? _wtoi(arguments[3]) : 100000;
		LocalFree(arguments);
		std::ofstream(output) << WMPGMeasureSameClubPairs(scenarios);
		return 0;
		}

#ifdef _DEBUG
	AllocConsole();

	FILE* stream = nullptr;
	freopen_s(&stream, "CONOUT$", "w", stdout);
	freopen_s(&stream, "CONOUT$", "w", stderr);
#endif

	WMPGApplication app;

	if (!app.Create())
		return -1;

	return app.Run();
	}