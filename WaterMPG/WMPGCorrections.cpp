#include "WMPGCorrections.h"

#include "WMPGCache.h"
#include "WMPGJsonWriter.h"
#include "WMPGMatchDay.h"

#include <WUJson.h>

#include <ctime>
#include <fstream>
#include <iterator>
#include <system_error>

namespace
	{
	const char* KindKey(WMPGCorrectionKind kind)
		{
		return kind == WMPGCorrectionKind::Position ? "poste" : "statut";
		}

	std::string Today()
		{
		const std::time_t now = std::time(nullptr);
		std::tm local {};
		localtime_s(&local, &now);
		char buffer[32];
		std::strftime(buffer, sizeof(buffer), "%Y-%m-%d %H:%M", &local);
		return buffer;
		}

	int ToInt(const Water::WUJson& json, int defaultValue)
		{
		return json.IsNumber() ? static_cast<int>(json.GetNumber()) : defaultValue;
		}
	}

const char* WMPGCorrectionKindName(WMPGCorrectionKind kind)
	{
	return kind == WMPGCorrectionKind::Position ? "Poste" : "Statut";
	}

std::string WMPGCorrectionValueName(WMPGCorrectionKind kind, int value)
	{
	if (kind == WMPGCorrectionKind::Position)
		return WMPGPositionName(static_cast<WMPGPlayerPosition>(value));

	const auto availability = static_cast<WMPGPlayerAvailability>(value);
	if (availability == WMPGPlayerAvailability::Available) return "Disponible";
	const char* name = WMPGAvailabilityName(availability);
	return *name != '\0' ? name : "Inconnu";
	}

std::string WMPGCorrection::RangeText() const
	{
	if (toGameweek == 0) return "J" + std::to_string(fromGameweek) + " et suivantes";
	if (toGameweek == fromGameweek) return "J" + std::to_string(fromGameweek);
	return "J" + std::to_string(fromGameweek) + " a J" + std::to_string(toGameweek);
	}

std::filesystem::path WMPGCorrectionSet::FilePath(int championshipId)
	{
	return WMPGGetDataDirectory() / "corrections" / ("championnat_" + std::to_string(championshipId) + ".json");
	}

bool WMPGCorrectionSet::Load(int championshipId)
	{
	m_championshipId = championshipId;
	m_corrections.clear();

	std::ifstream stream(FilePath(championshipId), std::ios::binary);
	if (!stream) return true;     // Pas encore de corrections.

	try
		{
		const Water::WUJson root = Water::WUJson::Parse(std::string(std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>()));
		const Water::WUJson list = root.Get("corrections");
		if (!list.IsArray()) return true;

		for (const Water::WUJson& entry : list.GetArray())
			{
			WMPGCorrection correction;
			correction.playerId = entry.Get("playerId").GetString("");
			correction.playerName = entry.Get("playerName").GetString("");
			correction.kind = entry.Get("kind").GetString("") == "poste" ? WMPGCorrectionKind::Position : WMPGCorrectionKind::Availability;
			correction.value = ToInt(entry.Get("value"), 0);
			correction.fromGameweek = ToInt(entry.Get("from"), 1);
			correction.toGameweek = ToInt(entry.Get("to"), 0);
			correction.forced = entry.Get("forced").GetBool(false);
			correction.sourceValue = ToInt(entry.Get("source"), -1);
			correction.createdAt = entry.Get("createdAt").GetString("");

			// Fichier editable a la main : une valeur hors de l'enum (un poste sert d'indice de tableau) est ignoree.
			const int maximumValue = correction.kind == WMPGCorrectionKind::Position ? static_cast<int>(WMPG_POSITION_COUNT) - 1 : static_cast<int>(WMPGPlayerAvailability::Unknown);
			if (correction.value < 0 || correction.value > maximumValue) continue;

			if (!correction.playerId.empty()) m_corrections.push_back(std::move(correction));
			}
		return true;
		}
	catch (...)
		{
		return false;
		}
	}

bool WMPGCorrectionSet::Save() const
	{
	WMPGJsonWriter writer;
	writer.BeginObject();
	writer.Key("championshipId").Integer(m_championshipId);
	writer.Key("corrections").BeginArray();
	for (const WMPGCorrection& correction : m_corrections)
		{
		writer.BeginObject();
		writer.Key("playerId").String(correction.playerId);
		writer.Key("playerName").String(correction.playerName);
		writer.Key("kind").String(KindKey(correction.kind));
		writer.Key("value").Integer(correction.value);
		writer.Key("valueName").String(WMPGCorrectionValueName(correction.kind, correction.value));
		writer.Key("from").Integer(correction.fromGameweek);
		writer.Key("to").Integer(correction.toGameweek);
		writer.Key("forced").Bool(correction.forced);
		writer.Key("source").Integer(correction.sourceValue);
		writer.Key("createdAt").String(correction.createdAt);
		writer.EndObject();
		}
	writer.EndArray();
	writer.EndObject();

	const std::filesystem::path path = FilePath(m_championshipId);
	std::error_code error;
	std::filesystem::create_directories(path.parent_path(), error);

	std::ofstream stream(path, std::ios::binary | std::ios::trunc);
	if (!stream) return false;
	stream << writer.GetString();
	return static_cast<bool>(stream);
	}

void WMPGCorrectionSet::Add(WMPGCorrection correction)
	{
	if (correction.createdAt.empty()) correction.createdAt = Today();
	m_corrections.push_back(std::move(correction));
	}

void WMPGCorrectionSet::Remove(std::size_t index)
	{
	if (index < m_corrections.size())
		m_corrections.erase(m_corrections.begin() + static_cast<std::ptrdiff_t>(index));
	}

void WMPGCorrectionSet::SetForced(std::size_t index, bool forced)
	{
	if (index < m_corrections.size())
		m_corrections[index].forced = forced;
	}

// Contredite : non forcee, valeur MPG connue a la saisie et maintenant, et MPG donne une troisieme
// valeur (ni celle de la saisie, ni celle de la correction : si MPG s'aligne sur la correction, elle
// reste appliquee, sans effet).
WMPGCorrectionState WMPGCorrectionSet::StateOf(const WMPGCorrection& correction, int gameweek, int sourceValue)
	{
	if (!correction.Covers(gameweek)) return WMPGCorrectionState::Outside;
	if (!correction.forced && correction.sourceValue >= 0 && sourceValue >= 0 && sourceValue != correction.sourceValue && sourceValue != correction.value)
		return WMPGCorrectionState::Contradicted;
	return WMPGCorrectionState::Applied;
	}

const WMPGCorrection* WMPGCorrectionSet::Find(const std::string& playerId, WMPGCorrectionKind kind, int gameweek, int sourceValue) const
	{
	// La plus recente l'emporte.
	for (auto iterator = m_corrections.rbegin(); iterator != m_corrections.rend(); ++iterator)
		if (iterator->playerId == playerId && iterator->kind == kind && StateOf(*iterator, gameweek, sourceValue) == WMPGCorrectionState::Applied)
			return &*iterator;
	return nullptr;
	}

int WMPGCorrectionGameweek(const WMPGMercatoDataSet& dataSet)
	{
	if (dataSet.matchDay && dataSet.matchDay->realGameweek > 0) return dataSet.matchDay->realGameweek;
	return dataSet.league.firstGameweek;
	}

WMPGCorrectionReport WMPGApplyCorrections(const WMPGCorrectionSet& corrections, int gameweek, std::vector<WMPGPlayerProfile>& players)
	{
	WMPGCorrectionReport report;

	// Les valeurs MPG d'origine sont memorisees au premier passage : appliquer plusieurs fois (autre
	// journee, corrections modifiees) repart toujours des donnees MPG.
	std::map<std::string, std::vector<const WMPGCorrection*>> byPlayer;
	for (const WMPGCorrection& correction : corrections.GetCorrections())
		byPlayer[correction.playerId].push_back(&correction);

	for (WMPGPlayerProfile& player : players)
		{
		if (!player.mpgAvailability) player.mpgAvailability = player.availability;
		if (!player.mpgPosition) player.mpgPosition = player.position;
		player.availability = player.SourceAvailability();   // MPG complete par Betinf.
		player.position = *player.mpgPosition;

		const auto found = byPlayer.find(player.id);
		if (found == byPlayer.end()) continue;

		for (const WMPGCorrectionKind kind : { WMPGCorrectionKind::Availability, WMPGCorrectionKind::Position })
			{
			const int source = kind == WMPGCorrectionKind::Availability ? static_cast<int>(*player.mpgAvailability) : static_cast<int>(*player.mpgPosition);

			if (const WMPGCorrection* correction = corrections.Find(player.id, kind, gameweek, source))
				{
				if (kind == WMPGCorrectionKind::Availability) player.availability = static_cast<WMPGPlayerAvailability>(correction->value);
				else player.position = static_cast<WMPGPlayerPosition>(correction->value);
				report.applied++;
				continue;
				}

			for (const WMPGCorrection* correction : found->second)
				if (correction->kind == kind && WMPGCorrectionSet::StateOf(*correction, gameweek, source) == WMPGCorrectionState::Contradicted)
					report.contradicted.push_back(player.GetDisplayName() + " : correction " + WMPGCorrectionKindName(kind) + " \""
						+ WMPGCorrectionValueName(kind, correction->value) + "\" (" + correction->RangeText() + ") ignoree, MPG indique desormais \""
						+ WMPGCorrectionValueName(kind, source) + "\" (au lieu de \"" + WMPGCorrectionValueName(kind, correction->sourceValue) + "\" a la saisie).");
			}
		}

	return report;
	}

// Enum playerStatuses de l'application web MPG ; utilise aussi par WMPGApiDataProvider.
WMPGPlayerAvailability WMPGAvailabilityFromMpgStatus(int status)
	{
	switch (status)
		{
		case 1: return WMPGPlayerAvailability::Uncertain;
		case 2: return WMPGPlayerAvailability::Injured;
		case 3: return WMPGPlayerAvailability::Suspended;
		case 6: return WMPGPlayerAvailability::Absent;
		default: return WMPGPlayerAvailability::Available;   // 4 / 5 : match reporte / avance.
		}
	}
