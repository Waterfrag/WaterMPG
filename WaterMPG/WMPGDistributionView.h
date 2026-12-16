#pragma once

// Courbe d'une distribution simulee (WMPGDistribution) : valeur en abscisse, nombre de
// simulations en ordonnee, moyenne, mediane, 20e et 80e centiles marques.

#include "WMPGDistribution.h"

#include <optional>
#include <string>

struct WMPGDistributionStyle
	{
	std::string title;                  // Premiere ligne de l'infobulle.
	std::string valueLabel;             // Grandeur en abscisse (legende).
	std::string explanation;            // Texte sous la courbe (facultatif).
	double binWidth = 0.0;              // 0 : automatique. Les classes sont centrees sur les multiples de binWidth.
	bool resultZones = false;           // Note de match : fond rouge sous -0,5 (defaite), vert au-dessus de 0,5 (victoire).
	std::optional<double> actual;       // Valeur reelle a marquer (post mortem).
	std::string missingLabel;           // Libelle des tirages sans valeur (ex. "sans note").
	int decimals = 2;
	};

// Dessine la courbe a la position courante.
void WMPGDrawDistribution(const WMPGDistribution& distribution, const WMPGDistributionStyle& style);

// Infobulle de l'element precedent (rien si la distribution est vide).
void WMPGDistributionTooltip(const WMPGDistribution& distribution, const WMPGDistributionStyle& style);

// Reglages communs : note des matchs simules d'une compo (WMPGMatchNote).
WMPGDistributionStyle WMPGMatchNoteStyle(const std::string& title);
