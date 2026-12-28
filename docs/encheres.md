# Enchères des ligues, révision r4 du 17 décembre 2026

Les réglages se trouvent dans **Formations simulées**. Les tournois gardent leur fonctionnement. Le modèle utilise les données déjà disponibles dans WaterMPG.

## Réglages

| Paramètre | Défaut | Rôle |
| --- | ---: | --- |
| joint.enabled | oui | Recherche conjointe avec shortlist.enabled et bids.optimal |
| joint.draws | 16 | Marchés communs pour la recherche |
| joint.validation | 64 | Marchés indépendants pour la validation |
| joint.passes | 1 | Passes de recherche, jusqu’à 6 |
| joint.newcomers | 5 | Nouveaux joueurs par poste (hors gardiens) proposés au redéploiement, 0 pour le désactiver |
| risk.enabled | oui | Arbitrage final et classement selon les résultats de match après enchères |
| risk.draws | 100 | Marchés du classement, distincts des deux premiers lots |
| risk.matches | 100 | Nombre de ces marchés rejoués sur le terrain, limité à risk.draws |
| risk.simulations | 200 | Scénarios pour choisir la compo de chaque match rejoué, puis autant d'autres pour la noter |
| risk.aversion | 0 | Poids du risque sur les points MPG et sur la recherche intermédiaire |

## Modèle de marché

Les ventes historiques sous la cote courante sont ramenées à celle-ci. Une enchère au plancher doit donc gagner les égalités sur cette masse. La distribution interpolée est conservée au-dessus. Les cotes historiques manquent pour estimer les surenchères relatives à la date de chaque vente.

Pour N coachs, r désigne le taux d’achat du tour parmi les ligues où le joueur est encore libre. F est la distribution conditionnelle du prix de vente. Avant contrainte de budget, avec la concurrence par défaut, chaque adversaire tire son offre dans la distribution individuelle (1 − r + r F)^(1/N). La masse sans mise vaut (1 − r)^(1/N). L’option bids.competition module la probabilité d’au moins une offre rivale, en conservant la distribution individuelle conditionnelle des prix. Sans historique exploitable, une distribution synthétique reprend le prix de marché estimé.

Les intentions initiales sont indépendantes entre joueurs. Une offre supérieure au solde d’un adversaire est ignorée. Au tour 1, ou si les soldes réels sont inconnus, le cumul de ses offres n’est pas limité : les taux et prix observés intègrent déjà le budget des coachs, et le compter deux fois surestimait nos chances (de 1 à 2 points en général, jusqu’à 5, mesuré le 24 décembre 2026). Aux tours suivants, avec les soldes réels, il réserve ses crédits offre après offre dans un ordre aléatoire. Une permutation des coachs tranche les égalités à chaque tour simulé. Avec `bids.early` (activé par défaut), nos offres sont réputées déposées les premières et gagnent toutes les égalités, comme le veut la règle MPG de l’offre la plus ancienne ; entre adversaires, l’ordre reste tiré au sort. Le vainqueur paie son offre, les perdants récupèrent leurs crédits. Les adversaires démarrent avec le budget de la ligue. Pour une analyse commencée après le premier tour, leur solde est approximé par le nôtre. Le modèle ignore leurs préférences, leurs quotas par poste et leur effectif exact.

Le solveur choisit les replis parmi les joueurs encore libres au prix de marché, avant de connaître les offres suivantes. Ces mises affrontent les budgets adverses restants. En cas de perte, le solveur complète une dernière fois au prix de marché, sans nouvelle concurrence. Les taux disponibles couvrent trois tours et le dernier taux sert au-delà. Les distributions de prix proviennent du premier tour.

## Choix des enchères

1. Les mises individuelles donnent le plan initial. Une passe teste un retrait, un ajout ou une substitution au même poste, puis trois mouvements de prix de 6, 3 et 1 crédits. Les nouveaux joueurs proviennent des replis identifiés lors du calcul de perte. Zéro retire la cible et ne produit aucune enchère. Un joueur retiré reste accessible si personne ne l’achète. Les joueurs déjà possédés sont maintenus.
   Avant ces mouvements, le redéploiement abandonne une cible (ou aucune) et mise ses crédits, au prix de marché, sur un ou deux nouveaux joueurs jouables, à tout poste. Une mise peu probable a en effet un coût : elle immobilise des crédits du tour 1, alors que les bons joueurs des autres postes sont partis au tour 2. Le coût de chaque abandon et le gain de chaque ajout sont mesurés séparément, les 16 meilleures sommes sont simulées, et la meilleure doit aussi gagner sur un lot distinct de `joint.validation` marchés. Au plus 10 redéploiements. Mesure du 22 décembre 2026 (tour 1, 6 coachs, 400 marchés d'audit) : objectif moyen +7,0 en Ligue 1 (5 formations sur 6 en nette hausse, aucune baisse) et +1,2 en Premier League (11 nettes hausses et 2 nettes baisses sur 20).
2. Chaque modification doit respecter la cote, le budget, les plafonds, les quotas et la profondeur configurée. Le solveur réévalue les titulaires et les remplaçants après modification. La recherche locale ne garantit pas l’optimum global et peut s’arrêter avant d’avoir retiré toutes les cibles marginales.
3. Le score du sac à dos sert à la recherche et à une première validation indépendante. Une proposition doit d’abord réduire les échecs de reconstruction ou, à égalité, améliorer le score ajusté. Le solveur conserve la réserve explicite et les plafonds absolus par poste pour les replis. Les parts relatives par poste sont relâchées.
4. Si risk.enabled est actif, le plan initial et la proposition validée affrontent les mêmes marchés supplémentaires. Les probabilités affichées (mise et courbe) ne viennent pas de ce lot : elles suivent la formule (1 − r + r F(b))^((N − 1)/N), égalités gagnées avec `bids.early` et partagées sinon, sans contrainte de budget adverse. Les premières issues du lot sont rejouées en matchs avec une référence par marché en rotation, commune à toutes les stratégies. Les journées et les simulations par match suivent les paramètres gameweeks et simulations. Une issue irréalisable rejouée rapporte zéro.
5. Le nombre d’échecs sur tout le lot reste prioritaire. À égalité, le score vaut la moyenne des points par journée moins risk.aversion multiplié par l’écart entre cette moyenne et celle du pire décile (au moins une issue). Le même critère classe les formations. Le plan initial gagne les égalités contre la proposition. Si risk.enabled est désactivé, la validation intermédiaire décide seule des mises et le classement porte sur les effectifs idéaux.

Le petit échantillon de matchs par défaut limite le temps de calcul. Sa dispersion reflète aussi les références affrontées. Le signe égal de l’interface estime seulement le bruit des matchs idéaux. Il ne couvre ni l’incertitude du marché ni celle de la calibration. Les résultats servant à choisir les stratégies ne sont pas un test hors échantillon de leur performance réelle.

## Vérifications r4

Le script tests/run.sh couvre le moteur, le plancher, les égalités, l’annulation, les retraits et substitutions, la réservation du budget adverse, le remboursement des mises perdues et un deuxième tour disputé.

Essai local sur 539 profils de Premier League, ligue de 8, budget de 500 M. Données reconstruites à partir des agrégats disponibles, minutes estimées à 90 par titularisation, sans les détails récents, indisponibilités manuelles ni ClubElo.

- Sur les 23 mises fournies à 482 M, en 5-3-2, sans ajouter de nouveaux noms, 64 marchés de recherche, 512 de validation et 3 passes ont produit 20 mises à 459 M. Le score intermédiaire passe de 541,67 à 548,42 avec une reconstruction impossible sur 512 de chaque côté. Gibbs-White reste à 24 M. Ce test isole la recherche locale et ne mesure aucun gain en points MPG.
- En repartant du catalogue complet, neuf candidats ont été comparés sur une journée et 100 simulations par confrontation, en 45,4 secondes sur la machine de test. Vérification des cotes, des plafonds affichés, des doublons, du minimum par poste, des coûts, du budget et de la distribution des points. Le candidat retenu engage 462 M. Le temps par défaut sur six journées et 800 simulations sera supérieur.

---

## Historique de la r3

Les hypothèses et mesures qui suivent décrivent uniquement la version précédente.

### Optimisation conjointe des enchères

Révision r3 du 17 décembre 2026. Le calcul concerne le mercato des ligues. Il conserve la liste de joueurs de chaque candidat et modifie uniquement les mises. Dans les paramètres de l’optimiseur **Formations simulées**, ouvrir **Optimisation conjointe des mises**.

| Paramètre | Défaut | Fonction |
| --- | ---: | --- |
| joint.enabled | oui | Active la recherche locale si shortlist.enabled et bids.optimal sont actifs, hors tournoi |
| joint.draws | 16 | Nombre de marchés communs de recherche |
| joint.validation | 64 | Nombre de marchés indépendants pour comparer la proposition au vecteur initial |
| joint.passes | 1 | Nombre maximal de parcours des pas de 6, 3 et 1 crédits |
| risk.aversion | 0 | Poids supplémentaire accordé aux 10 % d’effectifs les moins bons |

Désactiver joint.enabled conserve les mises individuelles avec le modèle de concurrence corrigé. L’option risk.enabled contrôle le classement final des candidats. L’optimisation conjointe reste disponible quand cette option est désactivée. Les valeurs initiales privilégient le temps de calcul. Le test approfondi ci-dessous utilise 64 marchés de recherche, 512 de validation et 3 passes.

### Probabilité d’acquisition

Pour N coachs, r est le taux d’achat du tour parmi les ligues où le joueur est encore libre. F est la fonction de répartition du prix de vente, interpolée entre les quantiles observés. La distribution du maximum de toutes les enchères, masse sans acheteur comprise, est H(x) = 1 − r + r F(x).

Sous l’hypothèse de N décisions indépendantes et de même loi, la distribution individuelle est H(x)^(1/N). Le maximum des N−1 rivaux a donc pour distribution H(x)^((N−1)/N). Le taux de départ des joueurs non ciblés devient 1 − (1 − r)^((N−1)/N).

Pour une mise entière b, poser L = H(b − 0,5)^(1/N) et U = H(b + 0,5)^(1/N). La probabilité de victoire vaut la moyenne des N termes L^j U^(N−1−j), pour j allant de 0 à N−1. Cette formule donne une chance sur k+1 en cas d’égalité avec k adversaires, sous hypothèse de priorité uniforme. Le paramètre bids.competition multiplie ensuite le risque de perdre, borné à 1.

Ces hypothèses restent à calibrer. Les prix proviennent du premier tour, y compris quand ils servent aux tours suivants. Si la taille de ligue exacte est indisponible, les quantiles de remplacement sont assimilés à ceux de la taille demandée. Les budgets et préférences des concurrents ne sont pas simulés individuellement. Les tirages de marché sont indépendants entre joueurs.

### Recherche

1. La solution individuelle existante sert de point de départ. Le calcul de perte en crédits par réduction de 10 % du budget reste une approximation pour cette étape et l’affichage.
2. Chaque marché tire un rang uniforme par joueur, stratifié sur le lot. Pour une cible, une enchère est gagnée quand son rang est inférieur à la probabilité d’acquisition. Cette méthode utilise le même seuil adverse implicite pour comparer toutes les mises. Un joueur perdu sort du marché. Les autres joueurs peuvent être acquis par les concurrents.
3. Pour chaque vecteur, les achats gagnés deviennent obligatoires. Seuls leurs prix sont soustraits du budget. Le sac à dos complète l’effectif parmi les joueurs encore disponibles, aux prix de marché, avec la réserve explicite et les plafonds de crédits par poste. Les parts relatives de budget par poste sont relâchées pour ce tour de repli. La complétion approxime les tours ultérieurs en une fois.
4. La recherche teste les hausses, les baisses et les transferts entre deux cibles pour chaque pas. Elle respecte la cote, le budget, les plafonds par ligne et le plafond individuel configuré. Elle accepte au plus un mouvement par pas. Une passe entière sans amélioration arrête la recherche. Les solutions ayant moins de reconstructions impossibles sont prioritaires. À nombre égal, le critère est la moyenne des scores réalisables diminuée de risk.aversion fois l’écart entre cette moyenne et celle du pire décile. La note est celle de l’objectif du sac à dos, qui tient compte des titulaires, de la profondeur et de la diversification.
5. Le vecteur proposé est comparé une seule fois au point de départ sur le lot de validation. Sans amélioration stricte, les mises initiales sont conservées. Les distributions de risque affichées dans le classement utilisent ensuite un troisième lot. Une amélioration sur le lot de validation ne garantit ni un optimum global ni des points supplémentaires en championnat.

Pour une même issue, le cache réutilise le résultat si les joueurs gagnés et la dépense totale sont identiques. La programmation dynamique écarte les états inaccessibles et réserve des places aux joueurs obligatoires. Les clubs sont indexés une fois par reconstruction pour les échanges locaux.

### Essai sur les 23 mises de Premier League

Hypothèse de travail en 5-3-2, huit coachs, tour 1, budget 500 M, plafond gardiens 45 M, aucune acquisition préalable, aversion nulle. L’essai part directement des 23 mises fournies. Le lancement classique du logiciel regénère aussi ses propres listes et ses propres mises initiales. Le résultat peut donc différer.

Données issues du cache fourni, 539 profils de Premier League, prix MPGStats du 15 décembre 2026, statistiques cumulées de la saison, calendrier des journées 16 à 29, moyennes et buts du pool. Les minutes ont été approximées par 90 fois les titularisations. Les statuts individuels, le détail des matchs, ClubElo et les corrections locales sont exclus. Les joueurs hors cibles sont considérés disponibles au début du premier tour. GCC 14.2, C++20, Linux.

| Cible modifiée | Mise fournie | Recherche approfondie |
| --- | ---: | ---: |
| Nicolas Jackson | 51 | 58 |
| Igor Thiago | 27 | 20 |
| Jean-Philippe Mateta | 22 | 16 |
| Morgan Rogers | 41 | 42 |
| Marcus Tavernier | 33 | 39 |
| Morgan Gibbs-White | 27 | 24 |
| Gabriel Magalhães | 32 | 29 |
| Keane Lewis-Potter | 24 | 28 |
| Luka Vuskovic | 21 | 24 |
| Konstantinos Tzolakis | 26 | 24 |

Les treize autres mises restent identiques, dont Bruno Fernandes à 31 M. Les deux vecteurs totalisent 482 M. Les réglages rapides ont produit un autre vecteur, également à 482 M. Les résultats sont sensibles au nombre de tirages et aux hypothèses sur les remplaçants.

### Audit indépendant

Le calcul approfondi a nécessité 4 391 reconstructions, validation comprise. Les deux vecteurs ont ensuite été comparés sur 2 000 marchés supplémentaires communs et indépendants avec une troisième stratégie qui répartit les 18 M restants entre Rogers, Tavernier et Fernandes à parts égales. Toutes les reconstructions ont été réalisables.

| Stratégie | Mises | Score moyen | Écart apparié vs départ | IC Monte Carlo à 95 % |
| --- | ---: | ---: | ---: | ---: |
| Mises fournies | 482 | 547,93 | 0 | — |
| Recherche approfondie | 482 | 551,49 | +3,55 | [+3,21 à +3,89] |
| +6 M sur chacun des trois milieux | 500 | 546,99 | −0,94 | [−1,13 à −0,75] |

Les intervalles mesurent le bruit des tirages conditionnellement au modèle. Ils excluent l'incertitude sur les données et le modèle des adversaires. L’écart de +3,55 correspond à environ +0,65 % du score d’effectif. Il ne se convertit pas directement en points MPG.

### Contrôles

Le script tests/run.sh exerce les probabilités, les égalités, les transferts, les économies, les dépenses, les plafonds, les résultats impossibles et l’annulation, ainsi que les tests de composition de r2. Une comparaison séparée entre les deux versions du sac à dos a donné les mêmes effectifs, objectifs et coûts dans 150 cas générés dont 105 réalisables. Une exécution de l’optimiseur complet sur le pool de Premier League a vérifié les contraintes de neuf candidats, avec une journée et 100 simulations de match par confrontation. Aucun appel réseau ni build Visual Studio n’a été réalisé.
