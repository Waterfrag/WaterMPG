#pragma once

// Diagnostic sans interface : WaterMPG.exe --selftest <fichier de sortie> [championnat] [coachs]
// Charge les donnees publiques MPG (sans token), execute tout le pipeline et
// ecrit un rapport texte. Utile pour verifier une modification de l'evaluation,
// de la cotation ou de l'optimisation.

#include <string>

int WMPGRunSelfTest(const std::wstring& commandLine);

// Backtest des previsions : WaterMPG.exe --modeltest <sortie> <championnat> [mpg_division_... ...] [depuis=N]
int WMPGRunModelTest(const std::wstring& commandLine);
