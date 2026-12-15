#pragma once

// Affichage / edition generique d'un WMPGParameterSet avec ImGui.
// Les groupes deviennent des sections repliables ; un groupe dont tous les
// parametres ont un rowLabel et un columnLabel est affiche en tableau.

class WMPGParameterSet;

// Renvoie true quand une modification vient d'etre validee (fin de saisie).
bool WMPGDrawParameterSet(WMPGParameterSet& parameters);
