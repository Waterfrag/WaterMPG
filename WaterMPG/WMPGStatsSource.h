#pragma once

// Statistiques d'encheres de MPGStats (www.mpgstats.fr, site communautaire gratuit) :
// pour chaque joueur d'un championnat, part des ligues ou il est achete a chaque tour et distribution
// du prix paye au premier tour, par taille de ligue.
//
// Un seul fichier par championnat (api.mpgstats.fr/leagues/{nom}.json, ~1,5 Mo), garde 24 h en cache :
// on ne sollicite le site qu'une fois par jour au plus.

#include "WMPGCache.h"
#include "WMPGMercatoData.h"

// Attache WMPGPlayerProfile::auctionMarket aux joueurs du championnat. Ajoute un avertissement au jeu de
// donnees si les statistiques sont indisponibles (le prix de marche retombe alors sur l'estimation generique).
void WMPGAttachAuctionMarkets(WMPGMercatoDataSet& dataSet, const WMPGCache& cache, bool forceRefresh);
