#pragma once

// Classement Elo des clubs de ClubElo (clubelo.com, site benevole) : une note par club, calculee
// uniquement depuis les resultats, comparable entre pays et divisions. Sert d'a priori a la force
// des clubs (backtest LDC : predit nettement mieux les matchs que les resultats de la saison lisses).
//
// Un classement complet par date (~1 700 clubs) : API CSV (api.clubelo.com/AAAA-MM-JJ), sinon la page
// du site a cette date. Le classement du jour est garde 24 h en cache, ceux des dates passees
// indefiniment : on ne sollicite le site qu'une fois par jour et par date au plus.

#include "WMPGCache.h"
#include <algorithm>
#include "WMPGMercatoData.h"

// Remplit WMPGClubProfile::eloHistory. history = true : ajoute le classement de la veille de chaque
// journee jouee (backtests ; un telechargement par journee la premiere fois). Avertissement pour les
// clubs non reconnus.
void WMPGAttachClubElo(WMPGMercatoDataSet& dataSet, const WMPGCache& cache, bool forceRefresh, bool history);

// Backtest d'une journee : on ne garde que les notes connues avant son premier match (pas de fuite
// d'information future). Sans date de match connue, aucun Elo n'est considere comme anterieur.
inline void WMPGTruncateClubElo(WMPGMercatoDataSet& dataSet, int gameweek)
	{
	std::string first;
	for (const WMPGFixture& fixture : dataSet.fixtures)
		if (fixture.gameweek == gameweek && fixture.date.size() >= 10 && (first.empty() || fixture.date.substr(0, 10) < first))
			first = fixture.date.substr(0, 10);
	for (auto& [id, club] : dataSet.clubs)
		std::erase_if(club.eloHistory, [&](const auto& entry) { return first.empty() || entry.first >= first; });
	}

// Nom normalise pour les rapprochements entre sources : minuscules ASCII sans accents ni ponctuation,
// sans les sigles de forme juridique (fc, ac, sc...). Sert aussi aux noms de joueurs (Betinf).
std::string WMPGNormalizeName(const std::string& text);
