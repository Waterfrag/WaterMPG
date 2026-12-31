# WaterMPG • Simulation et décision

Version du 17 décembre 2026, construite à partir de WaterMPG - Copy.zip.

## Utilisation

La solution Visual Studio 2022 attend le répertoire WaterTools à côté de WaterMPG. Les projets WaterUtils, WaterGraphics et WaterUI restent externes. Le ZIP contient les sources et les tests. Les réglages locaux, les jetons, le cache HTTP, les binaires et les répertoires Git et Visual Studio sont exclus. Les réglages existants de l’utilisateur conservent leurs valeurs.

Dans **Paramètres → Composition → Simulation**, choisir les paramètres suivants.

| Identifiant | Défaut | Effet |
| --- | --- | --- |
| decision | 0 | 0 maximise les points, 1 minimise le regret maximal, 2 maximise la fréquence de titre en saison régulière avec projection des playoffs |
| uncertainty | désactivé | Active les tirages de paramètres individuels |
| mixOpponent | activé | Utilise plusieurs formations adverses et le stock de bonus |
| stress | 0,5 | Amplitude en points de note du test gardien. Zéro désactive les perturbations |
| robustness | désactivé | Affiche les tests de robustesse (regret). Les huit hypothèses perturbées sont alors rejouées à chaque préparation, nettement plus longue. Ne change pas la compo |
| seasonDraws | 1 000 | Nombre de trajectoires du mode titre, de 100 à 10 000 |

**Préparation → Robustesse et validation** affiche les écarts entre finalistes à bonus fixé. Le regret et les victoires par hypothèse n'y figurent que si **Afficher les tests de robustesse** est coché ou si l'objectif est le regret (`decision` = 1), qui en a besoin pour choisir. Le nombre de simulations en haut de la fenêtre est la taille d'un lot. Le temps total comprend la recherche, la validation, les tests de sensibilité s'ils sont demandés et l’audit. Les calculs rapides du mercato et du coût futur des bonus conservent leur recherche réduite. Le calcul complet est plus long que dans la version initiale.

## Interpréter le résultat

1. Pour chaque rencontre connue, deux scores de club sont tirés. Pour chaque but d’un club, un unique buteur est tiré parmi ses joueurs présents ou la catégorie résiduelle qui représente les autres joueurs et les CSC. Le poids d’un joueur est son intensité divisée par le maximum entre la somme des intensités présentes et les buts attendus du club. Si la somme dépasse le total attendu, la renormalisation peut réduire la moyenne individuelle. Une affiche inconnue utilise une loi de Poisson individuelle. La contrainte collective ne peut alors pas être appliquée.
2. Les paramètres aléatoires utilisent une approximation empirique centrée sur les estimations existantes. La bêta suit la probabilité de présence, le multiplicateur gamma de moyenne 1 modifie les buts, une normale décale la note avec une erreur décroissante selon l’échantillon régularisé par poste. Les graines par joueur reproduisent ces tirages entre journées d’une même trajectoire lorsque les paramètres restent identiques. Les chocs de match changent par journée. Les probabilités 0 et 1 restent déterministes. Les hyperparamètres ne sont pas ajustés conjointement. Cette option expérimentale demande une calibration sur données réelles.
3. Chaque formation adverse complète reçoit un poids de 0,15 plus sa fréquence en nombre de journées, avec un poids supplémentaire de 2 pour la feuille de référence. Les titulaires et remplacements sont construits par l’heuristique existante. La probabilité de bonus combine fréquence passée et stock par journée restante, avec un poids de trois journées pour le stock. Sans stock connu, aucun bonus n'est inventé. L’oracle adverse reste prioritaire. La feuille affichée est une référence. Les scénarios partagent les mêmes choix adverses pour toutes les compositions.
4. La recherche affine les sept formations standard. La programmation dynamique détermine le bonus selon les points attendus. La décision finale compare ensuite les formations avec ce même bonus. Le 4-2-4 imposé ne laisse qu'une formation et ne déclenche pas la comparaison. Les diagnostics d’échanges et le tableau des formations décrivent la recherche sans bonus.
5. Le regret d’une formation est la plus grande différence avec la meilleure formation dans la même hypothèse. Les neuf hypothèses comprennent la valeur centrale et quatre paires de variations. Au réglage par défaut, elles modifient séparément le gardien adverse de ±0,5, la présence de ±10 points de pourcentage, la dispersion de ±15 % ou l'intensité offensive de ±15 %. Les variations du gardien s’ajoutent à la marge définie par l’utilisateur. Les hypothèses ne sont pas pondérées par une probabilité. La fréquence en tête compte les égalités.
6. La validation utilise une graine distincte de la recherche. En mode points, les candidats dont l’intervalle apparié inclut zéro face au premier reçoivent un lot supplémentaire commun. Après sélection, un autre lot indépendant sert à l’audit. L’intervalle ponctuel vaut la différence moyenne ±1,96 fois son erreur standard appariée. Il mesure le bruit Monte Carlo conditionnel au modèle. Il ne couvre ni les erreurs de modèle ni les comparaisons multiples. L’intervalle affiché reste en points même en mode titre.

## Comparer les gains

La recherche et la validation fixent la décision. Ensuite, le même lot d’audit sert à la feuille recommandée, à sa variante sans bonus, aux sept formations standard, à chaque bonus candidat et à la feuille enregistrée si elle est complète. L’audit ne modifie pas la décision. Son classement peut différer de celui de la recherche.

Pour le bonus recommandé, le gain est la différence de points attendus entre les deux feuilles identiques avec et sans bonus. La seule exception est le 4-2-4, qui exige son bonus. Sa référence est la meilleure feuille standard sans bonus de la recherche, figée avant l’audit. Les autres bonus conservent leur propre feuille candidate et sont comparés à la même référence. Leur écart peut donc inclure une différence de composition. Le gain requis reste estimé lors de la recherche.

## Centrage des notes

Pour un joueur présent, soit r son intensité après tirage des paramètres, S la somme des intensités des buteurs présents modélisés et λ le nombre de buts attendu du club. La contribution moyenne à retirer est r × min(1, λ/S) × ratingPerGoal pour S positif, zéro sinon. Le calcul utilise λ même si le club vient de tirer zéro but. Les gardiens et absents reçoivent une intensité nulle. Sans affiche connue, le tirage individuel conserve son intensité r. Ce centrage corrige l’effet de la renormalisation avant arrondi au demi-point et bornage.

## Projection de ligue

Le chargement consulte les journées précédentes et futures de la division via le cache existant. Les scores officiels terminés initialisent le classement. Chaque trajectoire rejoue tous les autres matchs, avec un seul ensemble de performances par journée, commun à toutes les équipes. Les effectifs restent fixes. La projection utilise la dernière formation connue ou une feuille heuristique, des bonus consommés sans remise et la disponibilité courante pour la première journée. Les journées futures supposent un retour au statut disponible, avec les probabilités issues des historiques. La marge de sécurité du gardien s’applique à la recherche du match, pas à l’ensemble de la ligue.

Hypothèses de classement par points, différence de buts et buts marqués. Les ex æquo parfaits se partagent le titre hors playoffs. Les qualifiés sont les N premiers (`gameSettings.playoffsContestantsQuantity` : 2, 4, 6 ou 8), dans le tableau de MPG : le premier rencontre le dernier, le deuxième l’avant-dernier, puis les vainqueurs sont appariés dans le même ordre de tableau (à 8 : 1-8, 4-5, 3-6, 2-7, puis demi-finales 1-8 contre 4-5 et 3-6 contre 2-7). À 6, les deux premiers sont exemptés du barrage (4-5 et 3-6), puis le premier rencontre le vainqueur de 4-5 et le deuxième celui de 3-6. Les tours suivent les journées réelles consécutives. Les égalités sont départagées aléatoirement. À chaque tour de playoffs, chaque équipe utilise le premier bonus de stock positif dans l’ordre des clés de la std::map (ordre de l’énumération WMPGBonus, hors None). Le stock est décrémenté sans optimisation selon l’adversaire. Cette convention et le tableau simulé peuvent différer des pratiques de la ligue.

La projection s’applique pendant la saison régulière, sous réserve d’un calendrier régulier complet, de scores passés validés, d’effectifs distincts exploitables et d’affiches réelles connues. Une division en direct avec un score non validé, un tournoi, un playoff déjà commencé ou une donnée manquante peuvent déclencher un retour explicite aux points. Les probabilités restent des estimations conditionnelles aux hypothèses. Dans ce mode, le choix du bonus et le recrutement ne sont pas réoptimisés sur la probabilité de titre ; les bonus à garder pour les playoffs le sont à part (docs/match.md, étape 5).

## Post mortem

Cocher **Comparer à l’optimiseur de compo**. Les lignes **Avant match sans bonus** rejouent, pour chaque formation, les titulaires, le banc, le capitaine et les seuils choisis à partir des informations antérieures. L’adversaire rejoué conserve sa feuille finale. Les lignes optimales existantes exploitent les résultats connus. Pour comparer à bonus égal, désactiver le bonus des compositions optimales. Les modes oracle restent réservés au diagnostic.

La commande `WaterMPG.exe --postmortem rapport.txt CODE_LIGUE optimiseur sansbonus` produit deux familles de lignes supplémentaires.

- `AVANT;journee;formation;points_prevus;points_reels;points_moyens_contre_tous`
- `BOOT;formation_A;formation_B;journees;ecart_A_moins_B;borne_basse;borne_haute`

BOOT tire 4 000 échantillons de journées avec remise à partir de deux journées communes. Chaque journée contribue par sa moyenne contre tous. Les quantiles à 2,5 % et 97,5 % sont descriptifs, surtout sur une saison courte. Le post mortem ne reconstruit pas le calendrier futur complet utilisé en mode titre.

## Vérification

Depuis WaterMPG sous Linux avec GCC C++20, lancer `sh tests/run.sh`. Le script compile le moteur et l’optimiseur en isolant la persistance JSON. Les assertions portent sur des effectifs synthétiques. Elles ne constituent pas une mesure de gain sportif. Les vérifications locales n’incluent pas le build Visual Studio, l’interface ImGui, les appels authentifiés ni un backtest complet en conditions réelles.
