#pragma once

// Affichage / edition generique d'un WMPGParameterSet avec ImGui.
// Les groupes deviennent des sections repliables ; un groupe dont tous les
// parametres ont un rowLabel et un columnLabel est affiche en tableau.

class WMPGParameterSet;

// Les valeurs sont ecrites dans le jeu de parametres pendant la saisie (glissement du
// curseur) ; renvoie true quand une modification vient d'etre validee (fin de saisie,
// case a cocher, double clic droit = valeur par defaut) : c'est a ce moment que
// l'appelant sauvegarde et recalcule.
bool WMPGDrawParameterSet(WMPGParameterSet& parameters);
