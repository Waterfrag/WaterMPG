#pragma once

// Modes diagnostic sans interface (aiguillage dans main.cpp sur args[1]). Chaque fonction recoit la
// ligne de commande complete (GetCommandLineW : args[0] = executable, args[1] = mode, args[2] = sortie),
// ecrit un rapport texte dans le fichier de sortie et renvoie 0, meme en cas d'erreur (l'erreur est
// ecrite dans le rapport). Reference complete des arguments : en-tete de chaque fichier .cpp.

#include <string>

// WaterMPG.exe --selftest <sortie> [championnat] [coachs] [division|-|tournoi|mpg_tournament_...] [mpg_team_...] [live] [options]
// WaterMPG.exe --mercatotest <memes arguments> [sims=N] [journees=N]
// Charge les donnees MPG (token enregistre s'il existe), execute tout le pipeline du mercato et, si
// une journee est en cours, l'optimiseur de compo. --mercatotest ajoute la comparaison du terrain simule.
int WMPGRunSelfTest(const std::wstring& commandLine);

// Backtest des previsions : WaterMPG.exe --modeltest <sortie> <championnat> [mpg_division_... ...]
// [periode=a-b ...] [depuis=N] [jusqu=N] [set=nom;id=valeur;... ...] [detail] [evaluateur] [horizon=N]
int WMPGRunModelTest(const std::wstring& commandLine);

// Analyse post mortem (WMPGPostMortemTest.cpp) : WaterMPG.exe --postmortem <sortie> <code ligue | division | tournoi>
// [equipe] [sansbonus] [optimiseur] [tousdispo] [detail] [oracle] [adverse] [param:<id>=<valeur> ...]
int WMPGRunPostMortemTest(const std::wstring& commandLine);

#include <vector>
int WMPGRunScenarioCommand(const std::vector<std::wstring>& args);
