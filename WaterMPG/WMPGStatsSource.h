#pragma once

// Statistiques d'encheres de MPGStats (www.mpgstats.fr, site communautaire gratuit) :
// pour chaque joueur d'un championnat, part des ligues ou il est achete a chaque tour et distribution
// du prix paye au premier tour, par taille de ligue.
//
// Un seul fichier par championnat (api.mpgstats.fr/leagues/{nom}.json, ~1,5 Mo), garde 24 h en cache :
// on ne sollicite le site qu'une fois par jour au plus.

#include "WMPGCache.h"
#include "WMPGMercatoData.h"

#include <functional>

// Attache WMPGPlayerProfile::auctionMarket aux joueurs du championnat. Ajoute un avertissement au jeu de
// donnees si les statistiques sont indisponibles (le prix de marche retombe alors sur l'estimation generique).
void WMPGAttachAuctionMarkets(WMPGMercatoDataSet& dataSet, const WMPGCache& cache, bool forceRefresh);

// Remplace les encheres des joueurs les plus disputes par celles de la periode courte de MPGStats : les prix montent
// au fil des semaines et la periode par defaut est en retard. Un fichier par joueur (backend.mpgstats.fr/player/auctions) :
// au plus 60 telechargements par 24 h et par championnat, espaces, gardes 24 h (forceRefresh n'y change rien).
// A appeler apres WMPGAttachAuctionMarkets ; un joueur sans donnees recentes garde sa courbe.
void WMPGAttachRecentAuctions(WMPGMercatoDataSet& dataSet, const WMPGCache& cache,
	const std::function<bool()>& cancelled, const std::function<void(int done, int total)>& progress);
