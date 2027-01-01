#pragma once

// Courbe d'une distribution simulee (WMPGDistribution) : valeur en abscisse, nombre de
// simulations en ordonnee, moyenne, mediane, 20e et 80e centiles marques.

#include "WMPGDistribution.h"

#include <optional>
#include <string>
#include <utility>
#include <vector>

struct WMPGDistributionStyle
	{
	std::string title;                  // Premiere ligne de l'infobulle.
	std::string valueLabel;             // Grandeur en abscisse (legende).
	std::string explanation;            // Texte sous la courbe (facultatif).
	double binWidth = 0.0;              // 0 : automatique. Les classes sont centrees sur les multiples de binWidth.
	std::optional<std::pair<double, double>> range;   // Cadre impose, sans couper les queues : valeurs discretes et bornees (rang). Demande binWidth.
	bool reversed = false;              // Valeurs decroissantes de gauche a droite (rang : le 1er a droite). Incompatible avec resultZones.
	bool smooth = false;                // Densite lissee au lieu des barres : pour peu de tirages d'une valeur continue et positive.
	bool resultZones = false;           // Note de match : fond rouge sous -0,5 (defaite), vert au-dessus de 0,5 (victoire).
	std::optional<double> actual;       // Valeur reelle a marquer (post mortem).
	std::string missingLabel;           // Libelle des tirages sans valeur (ex. "sans note").
	int decimals = 2;
	};

// Dessine la courbe a la position courante.
void WMPGDrawDistribution(const WMPGDistribution& distribution, const WMPGDistributionStyle& style);

// Infobulle de l'element precedent (rien si la distribution est vide).
void WMPGDistributionTooltip(const WMPGDistribution& distribution, const WMPGDistributionStyle& style);

// Chances de remporter une enchere selon la mise : mise en abscisse, chances en ordonnee.
struct WMPGBidCurve
	{
	std::string title;
	int firstBid = 1;                   // Mise du premier point (la cote), puis un point par credit.
	std::vector<double> chances;        // 0..1.
	int bid = 0;                        // Mise conseillee, marquee sur la courbe.
	int maximum = 0;                    // Mise maximale, marquee si elle depasse la mise (0 : inconnue).
	std::string explanation;            // Texte sous la courbe (facultatif).
	};

void WMPGDrawBidCurve(const WMPGBidCurve& curve);

// Reglages communs : note des matchs simules d'une compo (WMPGMatchNote).
WMPGDistributionStyle WMPGMatchNoteStyle(const std::string& title);
