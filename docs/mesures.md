# Mesures de l’optimiseur du 17 décembre 2026

Journée 9 d’une ligue MPG de huit équipes, journée 16 de Ligue 2. Données reconstituées depuis le cache fourni, sans requête réseau. Le banc de mesure lit les effectifs et les stocks, les scores passés, les compositions et bonus historiques, le calendrier des 14 journées et les statistiques cumulées de 482 joueurs. Le match étudié regroupe 41 joueurs. Les cinq journées ultérieures servent au calcul du coût des bonus. Les 189 affiches réelles couvrent les journées 1 à 21.

Les statistiques individuelles utilisent les totaux de saison du pool. Les minutes sont approximées par 90 fois le nombre de titularisations. Les historiques individuels détaillés, les corrections manuelles, les statuts médicaux, ClubElo et la composition enregistrée sont exclus. Les réglages sont ceux du code, hormis le nombre de scénarios et l’objectif indiqué. L’incertitude paramétrique est désactivée. Le mode titre simule 1 000 saisons et la présence du diagnostic de titre a été contrôlée.

Linux, GCC 14.2, C++20, -O2. Temps interne de Optimize en millisecondes. Les versions sont exécutées successivement sur les mêmes données, avec une graine fixe par version. Le temps de chargement, l’interface et le réseau sont exclus. La dispersion reflète la durée d’exécution, pas la qualité prédictive. Les temps sous MSVC peuvent différer.

| Scénarios par lot | Version | Médiane (ms) | Mesures (ms) |
| ---: | --- | ---: | --- |
| 2000 | Originale | 785.0 | 778.9, 799.8, 742.6, 864.1, 785.0 |
| 2000 | Premier ZIP | 1841.4 | 1940.3, 1818.1, 1817.1, 1841.4, 1899.0 |
| 2000 | Corrigée, points | 1851.4 | 2120.8, 1837.7, 1851.4, 1786.0, 1894.4 |
| 2000 | Corrigée, titre | 2065.6 | 2086.2, 1949.1, 2065.6, 2003.7, 2171.6 |
| 10000 | Originale | 4076.8 | 4076.8, 4010.9, 4111.6 |
| 10000 | Corrigée, points | 8378.0 | 8843.4, 8378.0, 8132.2 |
| 10000 | Corrigée, titre | 8678.1 | 8678.1, 9067.9, 8485.8 |

La version originale est celle de WaterMPG - Copy.zip. Le premier ZIP est WaterMPG-2026-12-17.zip. La comparaison porte sur une seule journée et ne permet pas de généraliser les écarts à toute la saison.
