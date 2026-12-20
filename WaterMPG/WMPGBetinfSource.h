#pragma once

// Blessures et suspensions de Betinf (www.betinf.com) : une page HTML statique par championnat
// (france / england / spain / italy _injured.htm ; pas de Ligue 2), un tableau par club, une ligne par
// joueur : date de mise a jour (JJ.MM), "Prenom Nom (poste)", matchs, buts-passes, blessure, marqueur.
//
// Complete les statuts MPG, souvent partiels en debut de semaine : un joueur que MPG donne disponible
// prend le statut Betinf, sauf s'il a joue depuis la mise a jour de l'entree (ou, suspendu, si son club
// a joue depuis). MPG n'est jamais contredit dans l'autre sens ; les corrections manuelles passent apres.
//
// Une page est relue quand sa copie en cache a plus de 6 h. Le site demande 60 s entre deux requetes
// (robots.txt, Crawl-delay) : une page qui viendrait trop tot est remise a un chargement suivant
// (copie perimee utilisee en attendant). Ligue Super : une page par championnat reel des clubs.

#include "WMPGCache.h"
#include "WMPGMercatoData.h"

#include <string>
#include <vector>

// Duree de validite d'une page en cache.
constexpr long long WMPG_BETINF_MAX_AGE_SECONDS = 6 * 3600;

// Entree lue sur une page Betinf.
struct WMPGBetinfEntry
	{
	std::string club;       // Titre du tableau ("Le Havre", "PSG", "Manchester City").
	std::string name;       // "Cameron Archer" (sans accents).
	char position = 0;      // 'G', 'D', 'M', 'F' (0 si absent).
	std::string date;       // AAAA-MM-JJ (annee deduite de la date de la page).
	std::string reason;
	std::string marker;
	};

struct WMPGBetinfPage
	{
	std::string updated;    // "19.12.2026 07:15 GMT" (vide si absent).
	std::vector<WMPGBetinfEntry> entries;
	};

// Lecture d'une page (expose pour l'auto-test). Page vide si le format n'est pas reconnu.
WMPGBetinfPage WMPGParseBetinfPage(const std::string& html);

// Marqueur Betinf -> disponibilite : "s" suspendu, "?" incertain, "?+" disponible, ni marqueur ni motif
// absent, sinon ("?-", "-", blessure sans marqueur) blesse.
WMPGPlayerAvailability WMPGAvailabilityFromBetinfMarker(const std::string& marker, const std::string& reason);

// Remplit WMPGPlayerProfile::externalStatus et complete availability (voir plus haut). Avertissements :
// page indisponible ou reportee, clubs et joueurs Betinf non rapproches.
void WMPGAttachBetinfStatuses(WMPGMercatoDataSet& dataSet, const WMPGCache& cache, bool forceRefresh);
