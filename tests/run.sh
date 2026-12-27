#!/bin/sh
set -eu
cd "$(dirname "$0")/../WaterMPG"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
# Pas de dependance a WaterUtils pour les tests du moteur avec persistance binaire temporaire.
sed '/#include <WUJson.h>/d; /void WMPGParameterSet::ReadJson/,$d' WMPGParameters.cpp > "$tmp/Parameters.cpp"
gcc -O1 -DSQLITE_THREADSAFE=1 -DSQLITE_OMIT_LOAD_EXTENSION -c ThirdParty/sqlite3.c -o "$tmp/sqlite3.o"
gcc -O1 -c ThirdParty/lz4.c -o "$tmp/lz4.o"
g++ -std=c++20 -pthread -O1 -ffunction-sections -fdata-sections -Wl,--gc-sections -I. \
 ../tests/test.cpp "$tmp/Parameters.cpp" WMPGMatchDay.cpp WMPGMatchEngine.cpp WMPGMatchModel.cpp WMPGMercatoData.cpp "$tmp/sqlite3.o" "$tmp/lz4.o" -ldl -o "$tmp/test"
"$tmp/test"
g++ -std=c++20 -pthread -O1 -ffunction-sections -fdata-sections -Wl,--gc-sections -I. \
 ../tests/test_market.cpp WMPGMercatoData.cpp -o "$tmp/market"
"$tmp/market"
g++ -std=c++20 -pthread -O1 -ffunction-sections -fdata-sections -Wl,--gc-sections -I. \
 ../tests/test_history.cpp WMPGMatchHistory.cpp WMPGMercatoData.cpp -o "$tmp/history"
"$tmp/history"
g++ -std=c++20 -pthread -fsyntax-only WMPGSimulatedSquadOptimizer.cpp WMPGKnapsackSquadOptimizer.cpp
g++ -std=c++20 -pthread -O1 -ffunction-sections -fdata-sections -Wl,--gc-sections -I. \
 ../tests/test_rounds.cpp "$tmp/Parameters.cpp" WMPGKnapsackSquadOptimizer.cpp WMPGMercatoData.cpp -o "$tmp/rounds"
"$tmp/rounds"
