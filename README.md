# WaterMPG — Banque de simulations

Ouvrir WaterMPG.sln avec Visual Studio 2022 et compiler en Release x64 dans l'arborescence WaterTools habituelle. Les dépendances WaterTools du projet restent nécessaires. Le projet compile directement SQLite 3.51.3 et LZ4 1.10.0 depuis WaterMPG/ThirdParty.

## Fonctionnement

Le mercato simulé et l'optimiseur Monte Carlo utilisent automatiquement la banque. Les calculs tirent les scénarios en parallèle et les gardent en RAM. Ils ne lisent ni n'écrivent la base : les retirer est plus rapide que les relire, avec exactement les mêmes valeurs. La base sert à inspecter, vérifier ou interroger en SQL des simulations préparées à la main : charger le championnat puis ouvrir **Fichier → Banque de scénarios**. Choisir les journées et le nombre de tirages par lot. La fenêtre indique les lectures, les générations et les erreurs SQLite. Libérer la RAM conserve la base.

Chaque affiche est simulée avec les joueurs des deux clubs présents dans les données du championnat, triés par identifiant. La répartition des buts peut donc changer par rapport à une simulation limitée aux joueurs des deux effectifs MPG. Les joueurs hors effectif concourent aussi pour les buts. La banque conserve les scores des clubs, les notes brutes, les absences et les buts individuels. Le moteur applique ensuite la marge gardien et l'arrondi lors de la projection sur les effectifs MPG.

Les changements de budget, d'enchères, de formation ou de banc réutilisent les mêmes tirages à prévisions identiques. Les décisions MPG et les marchés d'enchères sont toujours recalculés. La validation des marchés rejoués, la robustesse, l'audit et le titre utilisent leurs propres lots quand les tirages ou les hypothèses diffèrent.

## Préparation en ligne de commande

Exécuter chaque commande séparément et attendre sa fin. Exemple pour six journées de Premier League.

```powershell
.\WaterMPG.exe --generate-scenarios --league PL --from 16 --to 21 --simulations 10000 --threads 4 --market-lots
.\WaterMPG.exe --validate-scenarios --league PL --from 16 --to 21 --simulations 10000 --market-lots
.\WaterMPG.exe --benchmark --league PL --from 16 --to 16 --simulations 10000 --all-lots
```

- Sans option de lot, la commande traite uniquement la recherche.
- `--market-lots` ajoute la validation. `--all-lots` inclut les variantes de robustesse (si `robustness` est activé ou `decision` = 1), les finalistes, l'audit et le titre. Chaque lot reçoit le nombre de tirages demandé. Le volume peut donc atteindre onze fois celui du lot principal.
- `--validate-scenarios` relit les blocs sur disque et signale les absences ou corruptions sans les réparer. Relancer la génération pour les reconstruire.
- `--benchmark` effectue deux passages en conservant le cache existant.
- `--league` accepte PL, L1, L2, LDC ou un identifiant numérique. Pour retrouver les mêmes prévisions, utiliser les mêmes réglages sauvegardés, corrections et données que dans l'interface. Au besoin, préciser `--division ID` et `--details`. L'option `--refresh` force le rafraîchissement des données source.
- Le rapport par défaut est WaterMPGData/WaterMPG_scenarios.txt. Utiliser `--output chemin` pour en changer. Codes de sortie 0 (succès), 1 (exception), 2 (rapport incomplet ou erreur de cache), 3 (échec d'écriture du rapport).

## Stockage et contrôle

La base WaterMPGData/WaterMPG.db se trouve à côté de l'exécutable dans le dossier des données. SQLite utilise le mode WAL. Le cache JSON des réponses API reste indépendant. Les blocs décompressés en RAM sont évincés par ordre de dernière utilisation, avec une limite de 512 Mio en x64 et 128 Mio en x86, hors blocs en cours d'utilisation et mémoire des optimiseurs. Si SQLite est indisponible, les calculs peuvent continuer en RAM. La préparation signale alors un échec de persistance.

- T_SIMULATION décrit une affiche et ses paramètres, dont la graine et les intensités.
- T_SIMULATION_BLOCK contient les blocs binaires LZ4 de 1 024 scénarios et leur somme de contrôle.
- T_SIMULATION_STATS contient les agrégats par joueur et par bloc.
- V_SIMULATION_PLAYER regroupe les statistiques par simulation et par joueur. Sélectionner une simulation pour éviter de mélanger des versions de prévisions ou des hypothèses différentes.

```sql
SELECT id, home_club, away_club, seed, environment, created_utc
FROM T_SIMULATION WHERE championship = '2' AND season = 2026 AND gameweek = 16;

SELECT player_id, samples, play_probability, mean_rating, mean_goals, score_probability
FROM V_SIMULATION_PLAYER WHERE simulation_id = :id
ORDER BY mean_goals DESC;
```

Pour 10 000 tirages, la banque stocke dix blocs, soit 10 240 scénarios par affiche. La vue SQL inclut les blocs entiers. Le rapport et les optimiseurs utilisent exactement le nombre demandé. Augmenter ce nombre réutilise le préfixe existant.

Une nouvelle empreinte est calculée quand les prévisions utiles, la graine, le format ou la version du compilateur changent. Les anciennes simulations restent sur disque jusqu'au nettoyage automatique :

- au démarrage de l'application, une base de plus de 1 Gio est supprimée en entier, y compris des simulations récentes, sauf si un autre programme l'utilise (nouvel essai au lancement suivant) ;
- au démarrage et à la fin de chaque génération, les simulations écrites il y a plus de 7 jours sont effacées et la place est rendue au disque.

Les modes en ligne de commande ne suppriment jamais la base entière. Le résultat du nettoyage s'affiche dans la fenêtre Banque de scénarios. Pour une purge complète à la main, fermer toutes les instances de WaterMPG puis supprimer uniquement WaterMPG.db et ses éventuels fichiers WaterMPG.db-wal et WaterMPG.db-shm. La prochaine utilisation reconstruira la banque.

## Tests

Sous Linux avec GCC et G++ C++20, lancer `bash tests/run.sh`. Le script teste le moteur hors interface, y compris les accès concurrents, la relecture, la corruption, la reprise en RAM, les enchères et les tours suivants. L'interface Windows et le chargement API nécessitent la solution complète.

Sources intégrées [SQLite](https://www.sqlite.org/2026/sqlite-amalgamation-3510300.zip) et [LZ4](https://github.com/lz4/lz4/tree/v1.10.0/lib). La licence LZ4 figure dans ThirdParty/LZ4-LICENSE.txt.
