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
// Nettoyage automatique (demarrage de l'application, fin d'une preparation) : simulations plus vieilles que
// MaxAgeDays effacees et, si wholeFile, base supprimee en entier au-dela de MaxDiskMiB. Resume (vide : rien a faire).
inline constexpr int MaxAgeDays = 7, MaxDiskMiB = 1024;
std::string Clean(bool wholeFile, std::uintmax_t maxBytes = std::uintmax_t(MaxDiskMiB)*1024*1024);
// Compute : calculs (RAM seule, plus rapide que relire la base). Generate : complete aussi la base.
enum class Action { Compute, Generate, Validate, Benchmark };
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
