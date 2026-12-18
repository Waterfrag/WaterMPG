#pragma once
#include "WMPGMercatoData.h"
#include "WMPGParameters.h"
#include <atomic>
#include <filesystem>
#include <string>
#include <cstdint>

namespace WMPGBank
{
inline constexpr int MemoryMiB = sizeof(void*)>=8 ? 512 : 128;
struct Statistics
	{
	std::uint64_t hits=0, reads=0, generated=0, corrupt=0, errors=0, bytes=0;
	std::uint64_t generationUs=0, readUs=0, writeUs=0, projectionUs=0;
	};
void SetDirectory(const std::filesystem::path& directory);
Statistics Stats();
std::string LastError();
void ReleaseMemory();
std::uintmax_t DiskBytes();
enum class Action { Generate, Validate, Benchmark };
struct Request
	{
	int first=1, last=1, count=10000, workers=4;
	bool allLots=false;
	Action action=Action::Generate;
	bool marketLots=false;
	};
struct Report { bool ok=false; std::string text; };
Report Prepare(const WMPGMercatoDataSet&, const WMPGParameterSet&, const Request&, const std::atomic<bool>* cancel=nullptr);
}
