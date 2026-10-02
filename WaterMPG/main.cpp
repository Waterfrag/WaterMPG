#include "WMPGApplication.h"
#ifdef _DEBUG
#include <Windows.h>
#include <cstdio>
#endif

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int)
	{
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