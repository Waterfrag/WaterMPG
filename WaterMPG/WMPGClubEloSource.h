#pragma once

// Classement Elo des clubs de ClubElo (clubelo.com, site benevole) : une note par club, calculee
// uniquement depuis les resultats, comparable entre pays et divisions. Sert d'a priori a la force
// des clubs (backtest LDC : predit nettement mieux les matchs que les resultats de la saison lisses).
//
// Un classement complet par date (~1 700 clubs) : API CSV (api.clubelo.com/AAAA-MM-JJ), sinon la page
// du site a cette date. Le classement du jour est garde 24 h en cache, ceux des dates passees
// indefiniment : on ne sollicite le site qu'une fois par jour et par date au plus.

#include "WMPGCache.h"
#include "WMPGMercatoData.h"

// Remplit WMPGClubProfile::eloHistory. history = true : ajoute le classement de la veille de chaque
// journee jouee (backtests ; un telechargement par journee la premiere fois). Avertissement pour les
// clubs non reconnus.
void WMPGAttachClubElo(WMPGMercatoDataSet& dataSet, const WMPGCache& cache, bool forceRefresh, bool history);

// Retire les notes Elo datees du jour du premier match de la journee ou plus tard (backtests).
void WMPGTruncateClubElo(WMPGMercatoDataSet& dataSet, int gameweek);
