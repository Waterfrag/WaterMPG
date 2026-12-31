#include "WMPGSimulatedSquadOptimizer.h"
#include "WMPGJointBids.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <functional>
#include <map>
#include <exception>
#include <future>
#include <mutex>
#include <numeric>
#include <optional>
#include <random>
#include <set>
#include <stdexcept>
#include <thread>

namespace
	{
	struct Variant
		{
		const char* label;
		int defenders;
		int midfielders;
		int attackers;
		};

	// Formations classiques, puis effectifs polyvalents : titulaires valorises pour deux formations a la fois.
	const Variant VARIANTS[] =
		{
			{ "3-4-3", 3, 4, 3 },
			{ "3-5-2", 3, 5, 2 },
			{ "4-3-3", 4, 3, 3 },
			{ "4-4-2", 4, 4, 2 },
			{ "4-5-1", 4, 5, 1 },
			{ "5-3-2", 5, 3, 2 },
			{ "5-4-1", 5, 4, 1 },
			{ "polyvalent 3-4-3 / 5-3-2", 5, 4, 3 },
			{ "polyvalent 3-4-3 / 4-3-3", 4, 4, 3 },
			{ "polyvalent 4-3-3 / 5-3-2", 5, 3, 3 },
		};

	struct Candidate
		{
		std::string label;
		const Variant* variant = nullptr;
		WMPGSquadPlan plan;
		std::vector<std::string> ids;       // Tries : detection des doublons.
		std::size_t excluded = static_cast<std::size_t>(-1);   // Cible la plus chere ecartee (strategie sans la star).
		std::string strategyNote;
		double points = 0.0;
		double matches = 0.0;

		// Mises et risque des encheres (ligues).
		std::vector<std::string> notes;
		std::pair<double, double> bidResult = { 0.0, 1.0 };
		double expectedWins = 0.0;
		double penalty = 0.0;
		double lossShare = 0.0;
		std::vector<float> matchPoints;
		int failures = 0;

		double Average() const { return matches > 0 ? points / matches : 0.0; }
		double Score() const { return Average() - penalty; }
		};

	std::string Format(const char* format, auto... values)
		{
		char buffer[1024];
		std::snprintf(buffer, sizeof(buffer), format, values...);
		return buffer;
		}

	// Joueur inconnu de MPGStats : encheres supposees centrees sur le prix de marche estime.
	WMPGAuctionMarket SyntheticMarket(int quotation, int market)
		{
		WMPGAuctionMarket result;
		WMPGAuctionMarket::Sample& sample = result.samples[0];
		const double spread = std::max(1, market - quotation);
		sample.sales = 100;
		sample.buyRate = { 0.6, 0.2, 0.05 };
		sample.quantiles = { { 0.0, double(quotation) }, { 0.25, quotation + 0.5 * spread }, { 0.5, quotation + spread },
			{ 0.75, quotation + 1.5 * spread }, { 1.0, quotation + 3.0 * spread } };
		return result;
		}

	int MarketPrice(const WMPGPlayerProfile& player, const WMPGBidRange& bid)
		{
		return std::max({ 1, player.quotation, static_cast<int>(std::lround(bid.marketEstimate)) });
		}

#include "WMPGJointMarket.inl"

	// Execute task(i) pour i dans [0, count) sur au plus `threads` threads (le thread appelant compris).
	// Chaque tache n'ecrit que dans ses propres donnees. Apres une exception (annulation comprise), plus
	// aucune tache ne demarre ; la premiere est relancee une fois tous les threads termines.
	void ParallelFor(std::size_t count, int threads, const std::function<void(std::size_t)>& task)
		{
		const std::size_t workers = std::min<std::size_t>(count, static_cast<std::size_t>(std::max(1, threads)));
		if (workers <= 1)
			{
			for (std::size_t i = 0; i < count; ++i) task(i);
			return;
			}
		std::atomic<std::size_t> next = 0;
		std::atomic<bool> failed = false;
		std::exception_ptr error;
		std::mutex errorMutex;
		auto work = [&]()
			{
			while (!failed)
				{
				const std::size_t i = next++;
				if (i >= count) return;
				try { task(i); }
				catch (...)
					{
					std::lock_guard lock(errorMutex);
					if (!error) error = std::current_exception();
					failed = true;
					}
				}
			};
		std::vector<std::thread> pool;
		for (std::size_t w = 1; w < workers; ++w) pool.emplace_back(work);
		work();
		for (std::thread& thread : pool) thread.join();
		if (error) std::rethrow_exception(error);
		}
	}

WMPGSimulatedSquadOptimizer::WMPGSimulatedSquadOptimizer(WMPGSquadOptimizer& baseOptimizer, WMPGLineupOptimizer& lineupOptimizer)
	: m_baseOptimizer(baseOptimizer), m_lineupOptimizer(lineupOptimizer)
	{
	m_parameters.SetCurrentGroup("Simulation des candidats");
	m_parameters.AddInt("gameweeks", "Journees simulees", 6, 1, 10, "Premieres journees de la periode jouees par chaque effectif candidat.");
	m_parameters.AddInt("simulations", "Simulations par match", 800, 100, 5000, "Scenarios joues pour chaque match d'un candidat contre un effectif de reference.");
	m_parameters.AddInt("side", "Terrain simule", 0, 0, 2,
		"0 : calendrier MPG reel s'il est connu, sinon domicile et exterieur alternes (a parts egales). 1 : toujours a domicile. 2 : toujours a l'exterieur. "
		"A domicile, notre defense gagne les egalites de note ; a l'exterieur, c'est l'attaquant adverse (ligue aller-retour).");
	m_parameters.AddBool("hybrids", "Effectifs polyvalents", true, "Ajoute des candidats valorises pour deux formations (ex : 3-4-3 et 5-3-2).");
	m_parameters.AddInt("threads", "Threads de calcul", 0, 0, 64,
		"Matchs simules, mises, recherche conjointe et risque sont repartis sur ce nombre de threads (0 : nombre de coeurs). "
		"Le resultat ne depend pas du nombre de threads.");

	m_parameters.SetCurrentGroup("Shortlist et mises");
	m_parameters.AddBool("shortlist.enabled", "Shortlist puis mises", true,
		"Ligues : 1) shortlist par poste au prix de marche estime, 2) effectif pioche dans la shortlist, 3) mise de chaque cible selon ce qu'on perd si elle nous echappe.");
	m_parameters.AddFloat("shortlist.tolerance", "Tolerance de la shortlist", 0.10, 0.0, 0.5,
		"Un joueur jouable reste dans la shortlist si sa note atteint (1 - tolerance) x la meilleure note disponible au meme prix de marche ou moins.");
	m_parameters.AddFloat("bids.reserve", "Reserve pour les surencheres", 0.08, 0.0, 0.3,
		"Part du budget non engagee au prix de marche : elle finance les surencheres sur les cibles difficiles a remplacer.");
	m_parameters.AddFloat("bids.lossShare", "Part de la perte misee", 0.5, 0.0, 1.0,
		"Mise = prix de marche + cette part de la perte (en credits) si le joueur nous echappe. La mise maximale ajoute la perte entiere.");
	m_parameters.AddBool("bids.optimal", "Mises au gain attendu", true,
		"Mise qui maximise chance de l'emporter x (valeur de la cible - mise), la chance venant des encheres observees sur MPGStats "
		"(taille de ligue et tour). Desactive : prix de marche + part de la perte ci-dessus.");
	m_parameters.AddFloat("bids.flatTolerance", "Tolerance du gain attendu", 0.05, 0.0, 0.3,
		"Parmi les mises dont le gain attendu est a moins de cette part du meilleur, la plus haute est retenue : quand la courbe est plate, "
		"quelques credits de plus achetent des chances de l'emporter pour un cout d'opportunite negligeable (0 : mise au gain strictement maximal).");

	m_parameters.AddFloat("bids.maxPlayerShare", "Mise max sur un joueur (part du budget)", 0.0, 0.0, 1.0,
		"Garde-fou : aucune mise ne depasse cette part du budget restant (0 : pas de limite). Limite une cible dont la valeur est surestimee "
		"(petits echantillons, ex. debut de Ligue des champions) et preserve le pouvoir de mise sur le reste de l'effectif.");
	m_parameters.AddFloat("bids.competition", "Multiplicateur de concurrence", 1.0, 0.5, 2.0,
		"Multiplie les taux d'achat MPGStats (chance qu'un adversaire achete le joueur a ce tour) : au-dessus de 1, on se croit moins seul sur chaque joueur.");
	m_parameters.AddBool("bids.early", "J'encheris tot", true,
		"A mise egale, MPG donne le joueur a l'offre la plus ancienne : en encherissant des le debut du tour, on gagne les egalites. "
		"Decoche : egalites partagees au hasard entre les coachs.");
	m_parameters.AddInt("bids.lossDraws", "Tirages pour la perte", 20, 0, 200,
		"Marches simules ou chaque cible est tour a tour gagnee puis perdue : joueurs achetes par les adversaires a ce tour (taux d'achat MPGStats), "
		"autres cibles gagnees selon leur mise, repli dispute au tour suivant. 0 : remplacants supposes toujours disponibles.");

	m_parameters.AddInt("bids.spreadFromTurn", "Miser tout le reste a partir du tour", 2, 0, 10,
		"A partir de ce tour, les credits que les mises laissent de cote vont la ou ils augmentent le plus la chance de l'emporter "
		"(budget et plafonds respectes ; rien n'est ajoute quand aucune chance n'augmente). 0 : desactive.");

	m_parameters.AddInt("fillers.lastTurn", "Remplacer les bouche-trous jusqu'au tour", 1, 0, 10,
		"Jusqu'a ce tour, un remplacant qui ne joue pas (sous le seuil d'un joueur jouable), pris seulement pour l'effectif minimal, laisse sa place "
		"a un joueur jouable du meme poste tente a sa cote, si le budget le permet et si l'effectif final y gagne. 0 : desactive.");

	m_parameters.AddFloat("early.preference", "Preference aux joueurs qui partent tot", 0.2, 0.0, 1.0,
		"A choisir entre plusieurs cibles, prefere celles qu'un adversaire risque d'acheter a ce tour (taux d'achat MPGStats du tour, parmi les ligues ou le joueur "
		"est encore libre). Valeur au moment du choix = note x (1 + ce reglage x cette chance). Essaie aussi de remplacer un ou deux remplacants peu disputes "
		"par un meilleur joueur tente a sa cote. Ni la note affichee, ni les points simules, ni la valeur qui fixe les mises n'en dependent. 0 : desactive.");

	m_parameters.SetCurrentGroup("Optimisation conjointe des mises");
	m_parameters.AddBool("joint.enabled", "Reoptimiser les mises ensemble", true,
		"Apres les mises individuelles, simule les encheres et reconstruit les effectifs. Conserve une modification seulement si elle gagne sur un lot independant.");
	m_parameters.AddInt("joint.draws", "Marches de recherche", 16, 4, 256, "Tirages stratifies communs aux hausses, baisses et transferts de 6, 3 et 1 credits.");
	m_parameters.AddInt("joint.validation", "Marches de validation", 64, 16, 1000, "Comparaison finale sur un second lot commun. Le risque est ensuite estime sur un troisieme lot.");
	m_parameters.AddInt("joint.passes", "Passes de recherche", 1, 1, 6, "Chaque passe teste retrait ou substitution, puis trois pas de prix. Augmenter pour explorer plus loin.");
	m_parameters.AddInt("joint.newcomers", "Nouveaux joueurs par poste", 5, 0, 20,
		"Defenseurs, milieux et attaquants jouables qui peuvent entrer dans les mises quand une cible est abandonnee : ses credits vont a un ou deux d'entre eux, a tout poste. 0 : desactive.");
	m_parameters.SetCurrentGroup("Strategie sans la star");
	m_parameters.AddBool("star.enabled", "Tester l'effectif sans la cible la plus chere", true,
		"Ligues : pour chaque formation, ajoute un candidat construit sans la cible la plus chere quand son prix de marche depasse nettement "
		"le deuxieme prix de l'effectif. Les credits liberes vont aux autres joueurs et aux surencheres ; les deux plans sont compares sur les memes marches.");
	m_parameters.AddFloat("star.gap", "Ecart minimal avec le 2e prix", 0.35, 0.0, 2.0,
		"Le candidat sans la star n'est cree que si prix de la cible la plus chere >= (1 + ecart) x deuxieme prix de l'effectif (0,35 : +35 %).");
	m_parameters.SetCurrentGroup("Risque des encheres");
	m_parameters.AddBool("risk.enabled", "Tenir compte des encheres perdues", true,
		"Classe les strategies sur les points MPG simules apres deux tours concurrents et une completion finale.");
	m_parameters.AddInt("risk.draws", "Issues tirees", 100, 20, 1000, "Marches communs pour estimer les taux d'acquisition et les echecs.");
	m_parameters.AddInt("risk.matches", "Marches rejoues en matchs", 100, 4, 1000,
		"Sous-ensemble commun des marches pour comparer les points MPG. Borne par le nombre d'issues tirees.");
	m_parameters.AddInt("risk.simulations", "Simulations par match rejoue", 200, 100, 2000,
		"Scenarios pour choisir la compo de chaque match des marches rejoues, puis autant d'autres pour la noter. Differents d'un marche a l'autre, communs aux strategies. L'incertitude vient surtout des encheres : mieux vaut plus de marches que plus de simulations.");
	m_parameters.AddFloat("risk.aversion", "Aversion au risque", 0.0, 0.0, 2.0,
		"Penalite supplementaire = ce coefficient x (perte moyenne des 10 % pires issues - perte moyenne). 0 : seule l'esperance compte "
		"(a augmenter si on est favori d'une ligue ou seule la premiere place compte).");
	}

WMPGSimulatedSquadOptimizer::SimulationResult WMPGSimulatedSquadOptimizer::Simulate(const WMPGMercatoDataSet& dataSet, const std::vector<std::string>& squad,
	const std::vector<Reference>& references, Side side, int gameweeks, int simulations, int threads, bool validationLot, int firstScenario) const
	{
	// Terrain de chaque journee simulee, avec son poids.
	struct Match { int gameweek; bool home; double weight; };
	std::vector<Match> matches;
	for (int g = 0; g < gameweeks; ++g)
		{
		const int gameweek = dataSet.league.firstGameweek + g;
		if (side == Side::Home || side == Side::Away)
			{
			matches.push_back({ gameweek, side == Side::Home, 1.0 });
			continue;
			}
		if (const auto known = dataSet.league.homeByGameweek.find(gameweek); known != dataSet.league.homeByGameweek.end())
			matches.push_back({ gameweek, known->second, 1.0 });
		else if (g % 2 == 1 || g + 1 < gameweeks)
			matches.push_back({ gameweek, g % 2 == 0, 1.0 });
		else
			{
			// Derniere journee d'un nombre impair : moitie domicile, moitie exterieur.
			matches.push_back({ gameweek, true, 0.5 });
			matches.push_back({ gameweek, false, 0.5 });
			}
		}

	// Tournoi : elimination directe sur terrain neutre. Aller simple : l'attaquant gagne les egalites des deux cotes.
	const bool tournament = dataSet.tournament.has_value();
	const WMPGTieBreak tieBreak = tournament || dataSet.league.oneWay ? WMPGTieBreak::Attacker : WMPGTieBreak::Home;

	// Un match par (reference, journee), joues en parallele ; somme dans l'ordre (resultat identique en sequentiel).
	struct Job { const Reference* reference; const Match* match; bool valid = false; double points = 0.0; };
	std::vector<Job> jobs;
	for (const Reference& reference : references)
		for (const Match& match : matches)
			jobs.push_back({ &reference, &match });

	ParallelFor(jobs.size(), threads, [&](std::size_t j)
			{
			const Reference& reference = *jobs[j].reference;
			const Match& match = *jobs[j].match;
			WMPGMatchDay day;
			day.phase = WMPGLeaguePhase::Preparation;
			day.myTeamId = "candidat";
			day.opponentTeamId = "reference";
			day.realGameweek = match.gameweek;
			day.home = match.home;
			day.tournament = tournament;
			day.tieBreak = tieBreak;

			WMPGCoachTeam me;
			me.id = day.myTeamId;
			me.name = "Candidat";
			me.squad = squad;
			WMPGCoachTeam opponent;
			opponent.id = day.opponentTeamId;
			opponent.name = "Reference";
			opponent.squad = reference.ids;
			day.teams[me.id] = std::move(me);
			day.teams[opponent.id] = std::move(opponent);

			ThrowIfCancelled();
			WMPGLineupInput lineupInput{ dataSet, day, m_cancel };
			lineupInput.quick = true;
			lineupInput.suspensionsServed = match.gameweek > dataSet.league.firstGameweek;
			lineupInput.validationLot=validationLot;
			lineupInput.firstScenario=firstScenario;
			lineupInput.checkScenarios=validationLot ? simulations : 0;
			lineupInput.simulations = simulations;
			const WMPGLineupPlan lineup = m_lineupOptimizer.Optimize(lineupInput);
			ThrowIfCancelled();   // Plan d'un calcul interrompu : incomplet.
			if (!lineup.valid) return;
			jobs[j].valid = true;
			jobs[j].points = lineup.evaluation.expectedPoints;
			});

	SimulationResult result;
	for (const Job& job : jobs)
		if (job.valid)
			{
			result.points += job.match->weight * job.points;
			result.matches += job.match->weight;
			}
	return result;
	}

std::string WMPGSimulatedSquadOptimizer::GetDescription() const
	{
	return "Construit un effectif par formation (et des effectifs polyvalents) avec l'optimiseur de base, puis les departage "
		"en simulant des matchs contre des effectifs de reference : formation, remplacements et capitaine choisis a chaque journee.";
	}

void WMPGSimulatedSquadOptimizer::ThrowIfCancelled() const
	{
	if (m_cancel != nullptr && m_cancel->load())
		throw std::runtime_error("Optimisation annulee.");
	}

WMPGSquadPlan WMPGSimulatedSquadOptimizer::Optimize(const WMPGOptimizerInput& input)
	{
	const auto start = std::chrono::steady_clock::now();

	// Annulation visible de Simulate pendant ce calcul seulement (le drapeau peut etre detruit ensuite).
	struct CancelScope
		{
		const std::atomic<bool>*& target;
		CancelScope(const std::atomic<bool>*& cancel, const std::atomic<bool>* value) : target(cancel) { target = value; }
		~CancelScope() { target = nullptr; }
		} cancelScope(m_cancel, input.cancelRequested);
	const WMPGMercatoDataSet& dataSet = input.dataSet;
	const int threads = m_parameters.GetInt("threads") > 0 ? m_parameters.GetInt("threads") : static_cast<int>(std::max(1u, std::thread::hardware_concurrency()));
	// Temps par etape (messages du resultat).
	auto stageStart = start;
	std::vector<std::pair<const char*, double>> stageTimes;
	auto endStage = [&](const char* name)
		{
		const auto now = std::chrono::steady_clock::now();
		stageTimes.emplace_back(name, std::chrono::duration<double>(now - stageStart).count());
		stageStart = now;
		};

	// --- 1. Candidats ---------------------------------------------------------
	// Reglages de l'optimiseur de base recopies : on ne modifie jamais ceux affiches dans l'interface.
	WMPGParameterSet& base = m_generator.GetParameters();
	for (const WMPGParameter& parameter : m_baseOptimizer.GetParameters().GetParameters())
		base.Set(parameter.id, parameter.value);
	const std::map<std::string, double> saved =
		{
			{ "formation.D", base.Get("formation.D") },
			{ "formation.M", base.Get("formation.M") },
			{ "formation.A", base.Get("formation.A") },
			{ "budget.maxShare.D", base.Get("budget.maxShare.D") },
			{ "budget.unspent", base.Get("budget.unspent") },
		};

	// --- 0. Shortlist (ligues) : joueurs efficaces a leur prix de marche ----------
	const bool useShortlist = m_parameters.GetBool("shortlist.enabled") && !dataSet.tournament.has_value();
	std::vector<WMPGBidRange> marketBids = input.bids;
	std::array<std::vector<std::size_t>, WMPG_POSITION_COUNT> shortlist;

	if (useShortlist)
		{
		const double tolerance = m_parameters.Get("shortlist.tolerance");
		const double playable = base.Get("depth.minStartProbability");

		std::array<std::vector<std::size_t>, WMPG_POSITION_COUNT> pool;
		for (std::size_t p = 0; p < dataSet.players.size(); ++p)
			if (input.available[p] && input.bids[p].affordable)
				pool[WMPGPositionIndex(dataSet.players[p].position)].push_back(p);

		std::set<std::size_t> kept;
		for (std::size_t position = 0; position < WMPG_POSITION_COUNT; ++position)
			{
			auto& players = pool[position];
			std::sort(players.begin(), players.end(), [&](std::size_t a, std::size_t b)
				{
				const int priceA = MarketPrice(dataSet.players[a], input.bids[a]);
				const int priceB = MarketPrice(dataSet.players[b], input.bids[b]);
				return priceA != priceB ? priceA < priceB : input.evaluations[a].score > input.evaluations[b].score;
				});

			// Meilleure note obtenable pour un prix de marche donne ou moins (joueurs jouables) : les joueurs sont
			// parcourus par prix croissant, par paliers de prix egal ; un joueur jouable de note > 0 est garde si
			// sa note >= frontiere - tolerance x |frontiere| (frontiere = meilleure note jouable a ce prix ou moins).
			double frontier = -1e18;
			std::size_t index = 0;
			while (index < players.size())
				{
				const int price = MarketPrice(dataSet.players[players[index]], input.bids[players[index]]);
				std::size_t end = index;
				while (end < players.size() && MarketPrice(dataSet.players[players[end]], input.bids[players[end]]) == price)
					{
					if (input.evaluations[players[end]].startProbability >= playable)
						frontier = std::max(frontier, input.evaluations[players[end]].score);
					end++;
					}

				for (std::size_t i = index; i < end; ++i)
					{
					const WMPGPlayerEvaluation& evaluation = input.evaluations[players[i]];
					if (evaluation.startProbability >= playable && evaluation.score > 0.0 && evaluation.score >= frontier - tolerance * std::abs(frontier))
						{
						shortlist[position].push_back(players[i]);
						kept.insert(players[i]);
						}
					}
				index = end;
				}

			// Bouche-trous : les moins chers, pour completer l'effectif minimal.
			for (std::size_t i = 0; i < players.size() && i < 4; ++i)
				kept.insert(players[i]);

			std::sort(shortlist[position].begin(), shortlist[position].end(), [&](std::size_t a, std::size_t b)
				{
				return input.evaluations[a].score > input.evaluations[b].score;
				});
			}

		// Joueurs hors shortlist (et hors bouche-trous) exclus ; les autres au prix de marche (mise = maximum).
		for (std::size_t p = 0; p < marketBids.size(); ++p)
			{
			if (!kept.contains(p))
				{
				marketBids[p].affordable = false;
				continue;
				}
			marketBids[p].target = marketBids[p].maximum = MarketPrice(dataSet.players[p], input.bids[p]);
			}

		// Reserve : une part du budget n'est pas engagee au prix de marche.
		base.Set("budget.unspent", base.Get("budget.unspent") + std::lround(m_parameters.Get("bids.reserve") * dataSet.mercato.remainingBudget));
		}

	// Chance qu'un joueur que l'on ne vise pas soit achete par un adversaire a ce tour (MPGStats ; inconnu : rarement achete) :
	// taux d'achat du tour / part des ligues ou il etait encore libre, x bids.competition, borne a [0, 1] (5 % si inconnu).
	const double competition = m_parameters.Get("bids.competition");
	const bool winTies = m_parameters.GetBool("bids.early");   // Offres deposees tot : egalites gagnees.
	std::vector<double> goneRate(dataSet.players.size(), 0.05);
	{
	const int coachCount = dataSet.league.coachCount;
	const int turn = std::clamp(dataSet.mercato.turn, 1, 3);
	for (std::size_t p = 0; p < dataSet.players.size(); ++p)
		if (const auto& market = dataSet.players[p].auctionMarket)
			if (market->Select(coachCount))
				goneRate[p] = std::clamp(competition * market->OpponentPurchaseRate(turn,coachCount),0.0,1.0);
	}

	// Preference aux joueurs qui partent tot : note majoree au moment de choisir les cibles seulement.
	const double earlyPreference = useShortlist && m_parameters.GetBool("bids.optimal") ? m_parameters.Get("early.preference") : 0.0;
	auto earlyBonus = [&](std::size_t p) { return earlyPreference * goneRate[p] * std::max(0.0, input.evaluations[p].score); };
	std::vector<WMPGPlayerEvaluation> preferred;
	if (earlyPreference > 0.0)
		{
		preferred = input.evaluations;
		for (std::size_t p = 0; p < preferred.size(); ++p) preferred[p].score += earlyBonus(p);
		}
	// Effectif choisi avec la preference, puis valorise (objectif, titulaires) avec les vraies notes.
	auto choose = [&](const std::vector<WMPGBidRange>& prices)
		{
		if (earlyPreference <= 0.0) return m_generator.Optimize({ dataSet, input.evaluations, prices, input.available });
		WMPGSquadPlan chosen = m_generator.Optimize({ dataSet, preferred, prices, input.available });
		if (!chosen.feasible) return chosen;
		std::vector<bool> only(input.available.size(), false);
		for (const WMPGSquadPick& pick : chosen.picks) only[pick.playerIndex] = input.available[pick.playerIndex];
		WMPGSquadPlan valued = m_generator.Optimize({ dataSet, input.evaluations, prices, only });
		if (valued.feasible && valued.picks.size() == chosen.picks.size()) return valued;
		for (WMPGSquadPick& pick : chosen.picks)   // Memes joueurs gardes : retirer la part de la preference.
			if (const double raised = preferred[pick.playerIndex].score; raised > 0.0)
				{
				const double extra = pick.value * earlyBonus(pick.playerIndex) / raised;
				pick.value -= extra;
				chosen.objective -= extra;
				}
		return chosen;
		};

	std::vector<Candidate> candidates;
	std::vector<std::string> failures;     // Raisons des formations impossibles, sans doublon.
	// Tournoi a effectif libre : chaque formation est aussi essayee avec un banc court (un remplacant jouable par ligne
	// de champ) et sans banc impose ; le second gardien reste demande. Les matchs simules
	// disent si les credits du banc valent mieux chez les titulaires.
	struct Bench { const char* suffix; int maximumDepth; };
	std::vector<Bench> benches = { { "", 99 } };
	if (dataSet.tournament && base.GetBool("tournament.freeSize"))
		benches.insert(benches.end(), { { " banc court", 1 }, { " sans banc", 0 } });
	for (const Bench& bench : benches)
	for (const Variant& variant : VARIANTS)
		{
		if (bench.maximumDepth < 99)
			for (const char* key : { "D", "M", "A" })
				base.Set(std::string("depth.") + key, std::min(bench.maximumDepth, m_baseOptimizer.GetParameters().GetInt(std::string("depth.") + key)));
		const bool hybrid = variant.defenders + variant.midfielders + variant.attackers > 10;
		if (hybrid && !m_parameters.GetBool("hybrids")) continue;

		base.Set("formation.D", variant.defenders);
		base.Set("formation.M", variant.midfielders);
		base.Set("formation.A", variant.attackers);
		// Une defense a 4 ou 5 titulaires a besoin de plus de budget que la part prevue pour 3.
		base.Set("budget.maxShare.D", std::min(1.0, saved.at("budget.maxShare.D") * variant.defenders / 3.0));

		WMPGSquadPlan plan = choose(marketBids);
		if (!plan.feasible)
			{
			for (const std::string& message : plan.messages)
				if (std::find(failures.begin(), failures.end(), message) == failures.end()) failures.push_back(message);
			continue;
			}

		std::vector<std::string> ids;
		for (const WMPGSquadPick& pick : plan.picks)
			ids.push_back(dataSet.players[pick.playerIndex].id);
		std::sort(ids.begin(), ids.end());

		const auto duplicate = std::find_if(candidates.begin(), candidates.end(), [&](const Candidate& c) { return c.ids == ids; });
		if (duplicate != candidates.end())
			{
			duplicate->label += std::string(", ") + variant.label + bench.suffix;
			continue;
			}

		// Strategie sans la star : la cible la plus chere, si elle domine nettement le deuxieme prix, est ecartee
		// et l'effectif reconstruit. Les credits liberes financent d'autres joueurs puis les surencheres.
		std::size_t star = static_cast<std::size_t>(-1);
		int top = 0, second = 0;
		for (const WMPGSquadPick& pick : plan.picks)
			{
			if (pick.price > top)
				{
				second = top;
				top = pick.price;
				star = pick.owned ? static_cast<std::size_t>(-1) : pick.playerIndex;
				}
			else second = std::max(second, pick.price);
			}
		candidates.push_back({ std::string(variant.label) + bench.suffix, &variant, std::move(plan), std::move(ids) });

		if (!useShortlist || !m_parameters.GetBool("star.enabled") || star == static_cast<std::size_t>(-1) || second <= 0
			|| top < (1.0 + m_parameters.Get("star.gap")) * second)
			continue;
		std::vector<WMPGBidRange> withoutStar = marketBids;
		withoutStar[star].affordable = false;
		WMPGSquadPlan alternative = choose(withoutStar);
		if (!alternative.feasible) continue;
		std::vector<std::string> alternativeIds;
		for (const WMPGSquadPick& pick : alternative.picks)
			alternativeIds.push_back(dataSet.players[pick.playerIndex].id);
		std::sort(alternativeIds.begin(), alternativeIds.end());
		if (std::any_of(candidates.begin(), candidates.end(), [&](const Candidate& c) { return c.ids == alternativeIds; })) continue;
		const std::string name = dataSet.players[star].GetDisplayName();
		Candidate without{ std::string(variant.label) + " sans " + name, &variant, std::move(alternative), std::move(alternativeIds) };
		without.excluded = star;
		without.strategyNote = Format("Sans %s : prix de marche %d, soit +%.0f %% sur le deuxieme prix de l'effectif (%d).",
			name.c_str(), top, 100.0 * (double(top) / second - 1.0), second);
		candidates.push_back(std::move(without));
		}

	if (candidates.empty())
		{
		WMPGSquadPlan plan;
		plan.messages.push_back("Aucun effectif candidat ne respecte les contraintes.");
		plan.messages.insert(plan.messages.end(), failures.begin(), failures.end());
		return plan;
		}

	// --- 2. Effectifs de reference : les familles 3-4-3, 4-3-3 et 5-3-2 ----------
	std::vector<const Candidate*> references;
	for (const char* family : { "3-4-3", "4-3-3", "5-3-2" })
		for (const Candidate& candidate : candidates)
			if (candidate.label.find(family) != std::string::npos && candidate.label.find("polyvalent") != 0 && candidate.excluded == static_cast<std::size_t>(-1)
				&& std::find(references.begin(), references.end(), &candidate) == references.end())
				{
				references.push_back(&candidate);
				break;
				}
	if (references.empty())
		references.push_back(&candidates.front());

	// --- 3. Matchs simules ----------------------------------------------------
	const int gameweeks = std::min(m_parameters.GetInt("gameweeks"), std::max(1, dataSet.league.GameweekCount()));
	const int simulations = m_parameters.GetInt("simulations");

	const Side side = static_cast<Side>(m_parameters.GetInt("side"));

	// Avant le tri : les pointeurs de reference designent des elements du tableau.
	std::string referenceLabels;
	m_lastReferences.clear();
	for (const Candidate* reference : references)
		{
		referenceLabels += (referenceLabels.empty() ? "" : ", ") + reference->label;
		m_lastReferences.push_back({ reference->label, reference->ids });
		}

	endStage("candidats");
	for (Candidate& candidate : candidates)
		{
		const SimulationResult result = Simulate(dataSet, candidate.ids, m_lastReferences, side, gameweeks, simulations, threads);
		candidate.points = result.points;
		candidate.matches = result.matches;
		}

	std::sort(candidates.begin(), candidates.end(), [](const Candidate& a, const Candidate& b) { return a.Average() > b.Average(); });
	endStage("matchs");

	// Bruit de simulation : ecart-type d'un match MPG ~1,3 point, sur simulations x matchs tirages. Seuil d'egalite
	// = 2 ecarts-types de la difference de deux moyennes independantes : 2 x 1,3 x racine(2 / tirages).
	const double noise = 2.0 * 1.3 * std::sqrt(2.0 / std::max(1.0, simulations * std::max(1.0, candidates.front().matches)));

	// --- Mises (ligues) : prix de marche + part de la perte si la cible nous echappe ---------
	// Calculees pour chaque candidat, pour pouvoir afficher l'effectif et les mises de chacun.
	std::vector<std::string> winnerCapNotes;
	const bool optimalBids = m_parameters.GetBool("bids.optimal");

	// Perte si une cible nous echappe : ses remplacants ont pu partir chez un adversaire au meme tour. Tirages communs a
	// toutes les cibles et a tous les candidats : joueur p parti au tirage d si goneDraws[d][p] < goneRate[p].
	const int lossDraws = useShortlist && optimalBids ? m_parameters.GetInt("bids.lossDraws") : 0;
	std::vector<std::vector<float>> goneDraws(static_cast<std::size_t>(std::max(0, lossDraws)));
	{
	std::mt19937 random(20261216);
	std::uniform_real_distribution<float> uniform(0.0f, 1.0f);
	for (auto& draw : goneDraws)
		{
		draw.resize(dataSet.players.size());
		for (float& value : draw) value = uniform(random);
		}
	}
	// Au tour suivant, tout joueur encore libre peut etre achete, pas seulement ceux de la shortlist.
	std::vector<WMPGBidRange> widerBids = input.bids;
	for (std::size_t p = 0; p < widerBids.size(); ++p)
		if (widerBids[p].affordable)
			widerBids[p].target = widerBids[p].maximum = MarketPrice(dataSet.players[p], input.bids[p]);

	// Appelee en parallele : chaque candidat a sa copie de l'optimiseur de base (parametres modifies) et ses notes.
	auto applyBids = [&](WMPGKnapsackSquadOptimizer& generator, std::vector<std::string>& capNotes, WMPGSquadPlan& target, const Variant& variant, std::size_t excluded) -> std::pair<double, double>
		{
		WMPGParameterSet& params = generator.GetParameters();
		// Candidat sans la star : elle reste hors de portee pour toutes les reconstructions de cette etape.
		std::vector<WMPGBidRange> candidateBids = marketBids;
		if (excluded < candidateBids.size()) candidateBids[excluded].affordable = false;
		const WMPGOptimizerInput candidateInput{ dataSet, input.evaluations, candidateBids, input.available };
		params.Set("formation.D", variant.defenders);
		params.Set("formation.M", variant.midfielders);
		params.Set("formation.A", variant.attackers);
		params.Set("budget.maxShare.D", std::min(1.0, saved.at("budget.maxShare.D") * variant.defenders / 3.0));

		const double reference = generator.Optimize(candidateInput).objective;

		// Valeur d'un credit : objectif perdu avec 10 % de budget en moins. La reserve est bornee par le parametre
		// budget.unspent (200 au plus) : on divise par la baisse de budget reellement appliquee.
		const double unspent = params.Get("budget.unspent");
		const int cut = std::max(1, static_cast<int>(dataSet.mercato.remainingBudget / 10));
		params.Set("budget.unspent", unspent + cut);
		const double appliedCut = params.Get("budget.unspent") - unspent;
		const WMPGSquadPlan poorer = generator.Optimize(candidateInput);
		params.Set("budget.unspent", unspent);
		const double perCredit = appliedCut > 0.0 && poorer.feasible && reference > poorer.objective ? (reference - poorer.objective) / appliedCut : 0.0;

		std::set<std::size_t> inSquad;
		for (const WMPGSquadPick& pick : target.picks) inSquad.insert(pick.playerIndex);

		// Perte si chaque cible nous echappe : l'effectif est reconstruit sans elle.
		for (WMPGSquadPick& pick : target.picks)
			{
			if (pick.owned) continue;
			ThrowIfCancelled();
			pick.market = pick.price;

			std::vector<WMPGBidRange> without = candidateBids;
			without[pick.playerIndex].affordable = false;
			const WMPGSquadPlan replanned = generator.Optimize({ dataSet, input.evaluations, without, input.available });

			// Irremplacable (effectif impossible sans elle, par ex. sous un plafond de ligne) : traite plus bas.
			double lost = std::max(0.0, reference - replanned.objective);
			if (replanned.feasible && !goneDraws.empty())
				{
				// Moyenne sur les tirages ou d'autres joueurs (hors effectif vise) sont partis. Si la shortlist ne suffit plus,
				// on complete parmi tous les joueurs libres au prix de marche.
				double sum = 0.0;
				for (const auto& draw : goneDraws)
					{
					std::vector<bool> available = input.available;
					for (std::size_t p = 0; p < available.size(); ++p)
						if (available[p] && !inSquad.contains(p) && draw[p] < goneRate[p]) available[p] = false;
					WMPGSquadPlan drawn = generator.Optimize({ dataSet, input.evaluations, without, available });
					if (!drawn.feasible)
						{
						std::vector<WMPGBidRange> wider = widerBids;
						wider[pick.playerIndex].affordable = false;
						drawn = generator.Optimize({ dataSet, input.evaluations, wider, available });
						}
					sum += drawn.feasible ? std::max(0.0, reference - drawn.objective) : std::max(0.0, reference - replanned.objective);
					}
				lost = sum / goneDraws.size();
				}
			pick.lossCredits = !replanned.feasible ? -1.0 : perCredit > 0.0 ? lost / perCredit : 0.0;

			// Repli : le meilleur nouveau joueur du meme poste.
			const std::size_t position = WMPGPositionIndex(dataSet.players[pick.playerIndex].position);
			double best = -1e18;
			for (const WMPGSquadPick& other : replanned.picks)
				if (!inSquad.contains(other.playerIndex) && WMPGPositionIndex(dataSet.players[other.playerIndex].position) == position
					&& input.evaluations[other.playerIndex].score > best)
					{
					best = input.evaluations[other.playerIndex].score;
					pick.fallback = other.playerIndex;
					}

			}

		// Cible irremplacable : autant que la cible remplacable la plus precieuse (sa perte totale, l'objectif entier,
		// ecraserait sinon toutes les surencheres).
		double maxLoss = 0.0;
		for (const WMPGSquadPick& pick : target.picks) if (!pick.owned) maxLoss = std::max(maxLoss, pick.lossCredits);
		for (WMPGSquadPick& pick : target.picks)
			if (!pick.owned && pick.lossCredits < 0.0) pick.lossCredits = maxLoss;

		const int reserve = static_cast<int>(std::lround(unspent - saved.at("budget.unspent")));
		capNotes.clear();

		if (optimalBids)
			{
			// --- Mise au gain attendu maximal ---------------------------------------------------
			// Chaque cible vaut pour nous son prix de marche + ce qu'on perd si elle nous echappe. Une mise b la
			// remporte avec la probabilite P(b) (MPGStats : personne d'autre ne l'achete a ce tour, ou la meilleure
			// autre mise est plus basse) ; on choisit b qui maximise P(b) x (valeur - b). Une enchere perdue ne coute
			// rien : ses credits reviennent au tour suivant. Le budget et les plafonds de ligne sont respectes par un
			// "prix du credit" (multiplicateurs de Lagrange) ajuste par dichotomie.
			const int coachCount = dataSet.league.coachCount;
			// Mise maximale sur un seul joueur (garde-fou) : jamais sous sa cote.
			const double playerShare = m_parameters.Get("bids.maxPlayerShare");
			const double flatTolerance = m_parameters.Get("bids.flatTolerance");
			const int playerCap = playerShare > 0.0 ? static_cast<int>(std::floor(playerShare * dataSet.mercato.remainingBudget)) : 1 << 20;
			const int turn = std::max(1, dataSet.mercato.turn);

			struct Target
				{
				WMPGSquadPick* pick = nullptr;
				std::size_t line = 0;
				int low = 1;
				double value = 0.0;
				bool observed = false;
				std::vector<double> chance;  // P(gagner) pour les mises low, low + 1, ...
				};
			std::vector<Target> targets;
			for (WMPGSquadPick& pick : target.picks)
				{
				if (pick.owned) continue;
				const WMPGPlayerProfile& player = dataSet.players[pick.playerIndex];
				Target t;
				t.pick = &pick;
				t.line = WMPGPositionIndex(player.position);
				t.low = std::max(1, player.quotation);
				t.value = pick.market + pick.lossCredits;
				t.observed = player.auctionMarket.has_value() && player.auctionMarket->Select(coachCount) != nullptr;
				const WMPGAuctionMarket market = t.observed ? *player.auctionMarket : SyntheticMarket(t.low, pick.market);
				const int high = std::max(t.low, std::min(static_cast<int>(std::ceil(t.value)), playerCap));
				for (int b = t.low; b <= high; ++b)
					t.chance.push_back(std::max(0.0, 1.0 - competition * (1.0 - market.WinProbability(b, turn, coachCount, t.low, winTies))));
				targets.push_back(std::move(t));
				}

			std::array<int, WMPG_POSITION_COUNT> lineCap = {};
			for (std::size_t line = 0; line < WMPG_POSITION_COUNT; ++line)
				lineCap[line] = params.GetInt(std::string("budget.maxCredits.") + "GDMA"[line]);

			std::vector<int> bids(targets.size());
			auto bestBid = [&](const Target& t, double penalty)
				{
				// Gain attendu maximal, puis la plus haute mise a moins de flatTolerance de ce gain : sur une courbe plate,
				// la mise la plus basse ne vaut pas mieux que les autres au bruit des estimations pres, et les credits de
				// plus augmentent la chance d'avoir la cible.
				std::size_t argmax = 0;
				double bestScore = -1e300;
				auto score = [&](std::size_t k) { return t.chance[k] * (t.value - (t.low + static_cast<int>(k))) - penalty * (t.low + static_cast<int>(k)); };
				for (std::size_t k = 0; k < t.chance.size(); ++k)
					if (score(k) > bestScore + 1e-12) { bestScore = score(k); argmax = k; }
				const double gain = t.chance[argmax] * (t.value - (t.low + static_cast<int>(argmax)));
				const double threshold = bestScore - flatTolerance * std::max(0.0, gain);
				std::size_t chosen = argmax;
				for (std::size_t k = t.chance.size(); k-- > argmax;)
					if (score(k) >= threshold) { chosen = k; break; }
				return t.low + static_cast<int>(chosen);
				};
			auto lineTotal = [&](std::size_t line, double penalty)
				{
				int total = 0;
				for (std::size_t i = 0; i < targets.size(); ++i)
					if (targets[i].line == line) { bids[i] = bestBid(targets[i], penalty); total += bids[i]; }
				return total;
				};
			// Bisection : plus petite penalite qui ramene le total sous la limite.
			auto smallestPenalty = [](const std::function<int(double)>& total, int limit)
				{
				if (total(0.0) <= limit) return 0.0;
				double low = 0.0, high = 1.0;
				while (total(high) > limit && high < 1e6) high *= 2.0;
				for (int iteration = 0; iteration < 40; ++iteration)
					{
					const double middle = 0.5 * (low + high);
					(total(middle) > limit ? low : high) = middle;
					}
				return high;
				};
			std::array<double, WMPG_POSITION_COUNT> linePenalty = {};
			auto solve = [&](double lambda)
				{
				int total = 0;
				for (std::size_t line = 0; line < WMPG_POSITION_COUNT; ++line)
					{
					linePenalty[line] = lineCap[line] > 0 ? smallestPenalty([&](double mu) { return lineTotal(line, lambda + mu); }, lineCap[line]) : 0.0;
					total += lineTotal(line, lambda + linePenalty[line]);
					}
				return total;
				};
			const int budgetForBids = target.budget + reserve;
			const double lambda = smallestPenalty(solve, budgetForBids);
			int total = solve(lambda);

			std::array<int, WMPG_POSITION_COUNT> lineBids = {}, uncappedBids = {};
			for (std::size_t i = 0; i < targets.size(); ++i) lineBids[targets[i].line] += bids[i];
			{
			const std::vector<int> kept = bids;
			for (std::size_t line = 0; line < WMPG_POSITION_COUNT; ++line)
				if (linePenalty[line] > 0.0) uncappedBids[line] = lineTotal(line, lambda);
			bids = kept;
			}

			// Eviter les multiples de 5 (mises rondes des adversaires) quand budget et plafond le permettent.
			for (std::size_t i = 0; i < targets.size(); ++i)
				{
				const std::size_t line = targets[i].line;
				if (bids[i] > targets[i].low && bids[i] % 5 == 0 && bids[i] < playerCap && total < budgetForBids && (lineCap[line] == 0 || lineBids[line] < lineCap[line]))
					{
					bids[i]++;
					lineBids[line]++;
					total++;
					}
				}

			target.totalCost = 0;
			target.spentByPosition = {};
			double expectedWins = 0.0, expectedSpend = 0.0;
			int unobserved = 0;
			for (std::size_t i = 0; i < targets.size(); ++i)
				{
				Target& t = targets[i];
				WMPGSquadPick& pick = *t.pick;
				pick.price = bids[i];
				const std::size_t k = static_cast<std::size_t>(bids[i] - t.low);
				pick.winProbability = k < t.chance.size() ? t.chance[k] : t.chance.back();
				// Mise maximale : la valeur de la cible (au-dela on y perd), dans le plafond de la ligne.
				pick.maximum = std::min(std::max(pick.price, static_cast<int>(std::floor(t.value))), std::max(pick.price, playerCap));
				if (lineCap[t.line] > 0)
					pick.maximum = std::max(pick.price, std::min(pick.maximum, lineCap[t.line] - (lineBids[t.line] - pick.price)));
				target.totalCost += pick.price;
				expectedWins += pick.winProbability;
				expectedSpend += pick.winProbability * pick.price;
				if (!t.observed) unobserved++;
				}
			for (const WMPGSquadPick& pick : target.picks)
				target.spentByPosition[WMPGPositionIndex(dataSet.players[pick.playerIndex].position)] += pick.price;

			capNotes.push_back(Format("Mises au gain attendu maximal (chance de l'emporter selon MPGStats, ligues de %d coachs, tour %d) : %zu cibles, "
				"%.1f remportees en moyenne, %.0f credits depenses en moyenne pour %d mises.", coachCount, turn, targets.size(), expectedWins, expectedSpend, total));
			if (lambda > 0.0)
				capNotes.push_back(Format("  Budget limitant : chaque credit mise doit rapporter %.2f credit de gain attendu.", lambda));
			for (const Target& t : targets)
				if (t.pick->price >= playerCap && t.pick->price > t.low)
					capNotes.push_back(Format("  Mise sur %s plafonnee a %d credits (%.0f %% du budget ; valeur estimee %.0f credits).",
						dataSet.players[t.pick->playerIndex].GetDisplayName().c_str(), playerCap, playerShare * 100.0, t.value));
			for (std::size_t line = 0; line < WMPG_POSITION_COUNT; ++line)
				if (linePenalty[line] > 0.0)
					capNotes.push_back(Format("  Plafond %c : %d credits (mises sans plafond : %d).", "GDMA"[line], lineCap[line], uncappedBids[line]));
			if (unobserved > 0)
				capNotes.push_back(Format("  %d cible(s) sans statistiques MPGStats : chances estimees autour du prix de marche.", unobserved));
			target.budget += reserve;
			return { perCredit, 1.0 };
			}

		// Surencheres financees par le budget non engage (reserve comprise).
		const int available = std::max(0, target.budget + reserve - target.totalCost);
		// Plafond des nouvelles mises par ligne (surencheres comprises) : le prix de marche le respecte deja
		// (l'optimiseur de base l'applique), les surencheres de la ligne sont reduites pour tenir dessous.
		std::array<int, WMPG_POSITION_COUNT> lineMarket = {};
		std::array<double, WMPG_POSITION_COUNT> rawExtra = {};
		for (const WMPGSquadPick& pick : target.picks)
			if (!pick.owned)
				{
				const std::size_t position = WMPGPositionIndex(dataSet.players[pick.playerIndex].position);
				lineMarket[position] += pick.market;
				rawExtra[position] += m_parameters.Get("bids.lossShare") * pick.lossCredits;
				}
		std::array<int, WMPG_POSITION_COUNT> lineCap = {};
		std::array<double, WMPG_POSITION_COUNT> lineRoom = {};
		for (std::size_t position = 0; position < WMPG_POSITION_COUNT; ++position)
			{
			lineCap[position] = params.GetInt(std::string("budget.maxCredits.") + "GDMA"[position]);
			lineRoom[position] = lineCap[position] > 0 ? std::max(0.0, static_cast<double>(lineCap[position] - lineMarket[position])) : 1e18;
			}

		// Reduction commune des surencheres pour tenir dans le budget, les lignes plafonnees ne prenant que leur
		// marge : ce que le plafond libere profite aux autres lignes.
		auto spent = [&](double s)
			{
			double total = 0.0;
			for (std::size_t position = 0; position < WMPG_POSITION_COUNT; ++position) total += std::min(rawExtra[position] * s, lineRoom[position]);
			return total;
			};
		double scale = 1.0;
		if (spent(1.0) > available)
			{
			double low = 0.0, high = 1.0;
			for (int iteration = 0; iteration < 50; ++iteration)
				{
				const double middle = 0.5 * (low + high);
				(spent(middle) > available ? high : low) = middle;
				}
			scale = low;
			}
		std::array<double, WMPG_POSITION_COUNT> lineExtra = {};
		std::array<double, WMPG_POSITION_COUNT> lineScale = { 1.0, 1.0, 1.0, 1.0 };
		for (std::size_t position = 0; position < WMPG_POSITION_COUNT; ++position)
			{
			lineExtra[position] = rawExtra[position] * scale;
			if (lineExtra[position] > lineRoom[position])
				lineScale[position] = lineRoom[position] / lineExtra[position];
			}

		target.totalCost = 0;
		target.spentByPosition = {};
		std::array<int, WMPG_POSITION_COUNT> lineBids = {};
		for (WMPGSquadPick& pick : target.picks)
			if (!pick.owned)
				{
				const std::size_t position = WMPGPositionIndex(dataSet.players[pick.playerIndex].position);
				pick.price = pick.market + static_cast<int>(std::floor(m_parameters.Get("bids.lossShare") * pick.lossCredits * scale * lineScale[position]));
				lineBids[position] += pick.price;
				}
		// Eviter les multiples de 5 (mises rondes des adversaires) : +1 si la ligne reste sous son plafond.
		for (WMPGSquadPick& pick : target.picks)
			{
			const std::size_t position = WMPGPositionIndex(dataSet.players[pick.playerIndex].position);
			if (!pick.owned)
				{
				if (pick.price > pick.market && pick.price % 5 == 0 && (lineCap[position] == 0 || lineBids[position] < lineCap[position]))
					{
					pick.price++;
					lineBids[position]++;
					}
				pick.maximum = std::max(pick.price, pick.market + static_cast<int>(std::lround(pick.lossCredits)));
				target.totalCost += pick.price;
				}
			target.spentByPosition[position] += pick.price;
			}

		// Mise maximale conseillee : ne pas depasser le plafond de la ligne en surencherissant sur un seul joueur.
		capNotes.clear();
		for (std::size_t position = 0; position < WMPG_POSITION_COUNT; ++position)
			{
			if (lineCap[position] == 0) continue;
			for (WMPGSquadPick& pick : target.picks)
				if (!pick.owned && WMPGPositionIndex(dataSet.players[pick.playerIndex].position) == position)
					pick.maximum = std::max(pick.price, std::min(pick.maximum, lineCap[position] - (lineBids[position] - pick.price)));
			if (lineScale[position] < 1.0)
				capNotes.push_back(Format("Plafond %c : %d credits ; surencheres ramenees de %.0f a %d credits (mises %d).", "GDMA"[position], lineCap[position],
					lineExtra[position], lineBids[position] - lineMarket[position], lineBids[position]));
			}
		target.budget += reserve;
		return { perCredit, scale };
		};

	if (useShortlist)
		ParallelFor(candidates.size(), threads, [&](std::size_t index)
			{
			Candidate& candidate = candidates[index];
			WMPGKnapsackSquadOptimizer generator = m_generator;
			std::vector<std::string> capNotes;
			candidate.bidResult = applyBids(generator, capNotes, candidate.plan, *candidate.variant, candidate.excluded);
			candidate.notes = std::move(capNotes);
			if (!candidate.strategyNote.empty()) candidate.notes.insert(candidate.notes.begin(), candidate.strategyNote);
			});
	endStage("mises");

	// Joueur sur lequel miser hors de l'effectif du sac a dos : libre, jouable, et disponible selon les reglages.
	auto bettable = [&](std::size_t p, std::size_t excluded)
		{
		if (!input.available[p] || !input.bids[p].affordable || p == excluded || input.evaluations[p].score <= 0.0
			|| input.evaluations[p].startProbability < base.Get("depth.minStartProbability")) return false;
		switch (dataSet.players[p].availability)
			{
			case WMPGPlayerAvailability::Injured:
			case WMPGPlayerAvailability::Absent: return !base.GetBool("exclude.injured");
			case WMPGPlayerAvailability::Suspended: return !base.GetBool("exclude.suspended");
			case WMPGPlayerAvailability::Uncertain: return !base.GetBool("exclude.uncertain");
			default: return true;
			}
		};
	// Nouveaux joueurs du redeploiement : par poste (hors gardiens), les meilleures notes absentes du plan.
	auto newcomersFor = [&](const Candidate& candidate)
		{
		std::vector<std::size_t> result;
		const std::size_t count = static_cast<std::size_t>(m_parameters.GetInt("joint.newcomers"));
		for (std::size_t line = 1; line < WMPG_POSITION_COUNT; ++line)
			{
			std::vector<std::size_t> pool;
			for (std::size_t p = 0; p < dataSet.players.size(); ++p)
				if (WMPGPositionIndex(dataSet.players[p].position) == line && bettable(p, candidate.excluded)
					&& std::none_of(candidate.plan.picks.begin(), candidate.plan.picks.end(), [&](const WMPGSquadPick& pick) { return pick.playerIndex == p; }))
					pool.push_back(p);
			std::stable_sort(pool.begin(), pool.end(), [&](std::size_t a, std::size_t b) { return input.evaluations[a].score + earlyBonus(a) > input.evaluations[b].score + earlyBonus(b); });
			if (pool.size() > count) pool.resize(count);
			result.insert(result.end(), pool.begin(), pool.end());
			}
		return result;
		};

	const bool assessRisk = useShortlist && optimalBids && m_parameters.GetBool("risk.enabled");
	// Cle = rang du candidat : plusieurs candidats peuvent partager une formation (strategie sans la star).
	std::vector<std::optional<Candidate>> originals(candidates.size());
	// Un nouvel effectif est construit pour chaque issue distincte du marche.
	if (useShortlist && optimalBids && m_parameters.GetBool("joint.enabled"))
		{
		WMPGKnapsackSquadOptimizer sharedCompletion=m_generator;
		{
		auto& config=sharedCompletion.GetParameters();
		config.Set("budget.unspent",saved.at("budget.unspent"));
		for (std::size_t line=0;line<WMPG_POSITION_COUNT;++line)
			config.Set(std::string("budget.maxShare.")+"GDMA"[line],1.0);
		}
		const int validation=m_parameters.GetInt("joint.validation");
		ParallelFor(candidates.size(),threads,[&](std::size_t index)
			{
			auto& candidate=candidates[index];
			ThrowIfCancelled();
			auto completion=sharedCompletion;
			auto& config=completion.GetParameters();
			config.Set("formation.D",candidate.variant->defenders);
			config.Set("formation.M",candidate.variant->midfielders);
			config.Set("formation.A",candidate.variant->attackers);
			const auto original=candidate;
			const auto result=ImproveBids(candidate.plan,input,completion,competition,
				m_parameters.Get("bids.maxPlayerShare"),m_parameters.GetInt("joint.draws"),validation,
				m_parameters.GetInt("joint.passes"),m_parameters.Get("risk.aversion"),newcomersFor(candidate),[&](){ThrowIfCancelled();},winTies);
			if (result.accepted)
				{
				std::vector<std::string> ids;
				for (const auto& pick:candidate.plan.picks) ids.push_back(dataSet.players[pick.playerIndex].id);
				std::sort(ids.begin(),ids.end());
				if (ids!=candidate.ids)
					{
					candidate.ids=std::move(ids);
					const auto ideal=Simulate(dataSet,candidate.ids,m_lastReferences,side,gameweeks,simulations,1);
					candidate.points=ideal.points;
					candidate.matches=ideal.matches;
					}
				if (assessRisk) originals[index]=original;
				double wins=0, spend=0;
				for (const auto& pick : candidate.plan.picks)
					if (!pick.owned) { wins+=pick.winProbability; spend+=pick.winProbability*pick.price; }
				candidate.notes.clear();
				candidate.notes.push_back(Format("Mises conjointes : %d credits engages sur %d, estimation avant contraintes adverses %.1f acquisitions et %.1f credits.",
					candidate.plan.totalCost,candidate.plan.budget,wins,spend));
				}
			candidate.notes.push_back(Format("Recherche conjointe : %d reconstructions, %d redeploiement(s), %s.",result.replans,result.redeployments,
				result.accepted ? "nouveau vecteur retenu" : "mises initiales conservees"));
			if (result.before.mean!=0 || result.proposed.mean!=0 || result.before.failures || result.proposed.failures)
				candidate.notes.push_back(Format("Validation sur %d marches : objectif moyen %.2f -> %.2f, issues impossibles %d -> %d.",
					validation,result.before.mean,result.proposed.mean,result.before.failures,result.proposed.failures));
			});
		}
	endStage("recherche conjointe");

	// Optimiseur qui complete un effectif apres le tour : la reserve est disponible et les parts de budget par poste
	// n'ont plus de sens sur les seuls credits restants.
	auto completionFor = [&](const Variant& variant)
		{
		WMPGKnapsackSquadOptimizer completion = m_generator;
		WMPGParameterSet& params = completion.GetParameters();
		params.Set("budget.unspent", saved.at("budget.unspent"));
		params.Set("formation.D", variant.defenders);
		params.Set("formation.M", variant.midfielders);
		params.Set("formation.A", variant.attackers);
		for (std::size_t line = 0; line < WMPG_POSITION_COUNT; ++line)
			params.Set(std::string("budget.maxShare.") + "GDMA"[line], 1.0);
		return completion;
		};

	// --- Bouche-trous des premiers tours ---------------------------------------------------------------------
	// MPG refuse de valider un tour si joueurs possedes + mises sont sous l'effectif minimal (2 G, 6 D, 6 M, 4 A). Un
	// remplacant qui ne joue pas, pris pour atteindre ce minimum, sera pourtant encore libre au tour suivant : sa place sert
	// plutot a tenter, a sa cote, un joueur jouable du meme poste, si l'effectif final y gagne. Sinon il reste dans la liste.
	auto replaceFillers = [&](Candidate& candidate, const std::vector<AuctionWorld>& worlds)
		{
		WMPGSquadPlan& target = candidate.plan;
		const double playable = base.Get("depth.minStartProbability");
		auto lineOf = [&](std::size_t player) { return WMPGPositionIndex(dataSet.players[player].position); };
		auto quotation = [&](std::size_t player) { return std::max(1, dataSet.players[player].quotation); };
		auto isFiller = [&](const WMPGSquadPick& pick) { return !pick.owned && !pick.starter && input.evaluations[pick.playerIndex].startProbability < playable; };
		if (std::none_of(target.picks.begin(), target.picks.end(), isFiller)) return;

		WMPGKnapsackSquadOptimizer completion = completionFor(*candidate.variant);
		const WMPGParameterSet& params = completion.GetParameters();
		WMPGMercatoDataSet drawn = dataSet;
		// Effectif final du marche, la mise `slot` du plan etant remplacee par (player, price).
		auto complete = [&](const AuctionWorld& world, std::size_t slot, std::size_t player, int price)
			{
			std::vector<std::pair<std::size_t, int>> acquisitions;
			for (std::size_t i = 0; i < target.picks.size(); ++i)
				{
				const WMPGSquadPick& pick = target.picks[i];
				const std::size_t p = i == slot ? player : pick.playerIndex;
				const int bid = i == slot ? price : pick.price;
				if (!pick.owned && world.Wins(p, bid)) acquisitions.emplace_back(p, bid);
				}
			return CompleteMarket(input, completion, drawn, widerBids, world, acquisitions);
			};
		auto selectable = [&](std::size_t p, const WMPGSquadPick& filler)
			{
			const std::size_t line = lineOf(p);
			if (line != lineOf(filler.playerIndex) || !bettable(p, candidate.excluded)) return false;
			const int more = quotation(p) - filler.price;
			const int lineCap = params.GetInt(std::string("budget.maxCredits.") + "GDMA"[line]);
			int sameClub = 0;
			for (const WMPGSquadPick& pick : target.picks)
				{
				if (pick.playerIndex == p) return false;
				if (&pick != &filler && dataSet.players[pick.playerIndex].clubId == dataSet.players[p].clubId) sameClub++;
				}
			return target.totalCost + more <= target.budget && (lineCap == 0 || target.spentByPosition[line] + more <= lineCap)
				&& sameClub < params.GetInt("club.maxPlayers");
			};

		std::string replaced, kept;
		for (std::size_t slot = 0; slot < target.picks.size(); ++slot)
			{
			const WMPGSquadPick filler = target.picks[slot];
			if (!isFiller(filler)) continue;
			auto winRate = [&](std::size_t p)
				{
				return double(std::count_if(worlds.begin(), worlds.end(), [&](const AuctionWorld& w) { return w.Wins(p, quotation(p)); })) / worlds.size();
				};
			// Les plus prometteurs : note x chance de l'avoir a sa cote dans ces marches.
			std::vector<std::pair<double, std::size_t>> options;
			for (std::size_t p = 0; p < dataSet.players.size(); ++p)
				if (selectable(p, target.picks[slot]))
					if (const double promise = input.evaluations[p].score * winRate(p); promise > 0.0) options.emplace_back(promise, p);
			std::sort(options.begin(), options.end(), [](const auto& a, const auto& b) { return a.first != b.first ? a.first > b.first : a.second < b.second; });
			if (options.size() > 10) options.resize(10);

			std::vector<WMPGSquadPlan> current;
			if (!options.empty())
				for (const AuctionWorld& world : worlds) { ThrowIfCancelled(); current.push_back(complete(world, slot, filler.playerIndex, filler.price)); }
			double bestGain = 0.0;
			std::optional<std::size_t> best;
			for (const auto& [promise, p] : options)
				{
				double gain = 0.0;
				bool impossible = false;
				for (std::size_t w = 0; w < worlds.size() && !impossible; ++w)
					{
					ThrowIfCancelled();
					const WMPGSquadPlan with = complete(worlds[w], slot, p, quotation(p));
					if (with.feasible && current[w].feasible) gain += with.objective - current[w].objective;
					else impossible = !with.feasible && current[w].feasible;
					}
				if (!impossible && gain > bestGain) { bestGain = gain; best = p; }
				}
			const std::string name = dataSet.players[filler.playerIndex].GetDisplayName() + Format(" (%d)", filler.price);
			if (!best)
				{
				kept += (kept.empty() ? "" : ", ") + name;
				continue;
				}

			WMPGSquadPick pick;
			pick.playerIndex = *best;
			pick.price = pick.maximum = quotation(*best);
			pick.market = MarketPrice(dataSet.players[*best], input.bids[*best]);
			pick.value = input.evaluations[*best].score;
			pick.winProbability = winRate(*best);
			target.totalCost += pick.price - filler.price;
			target.spentByPosition[lineOf(*best)] += pick.price - filler.price;
			target.picks[slot] = pick;
			replaced += (replaced.empty() ? "" : ", ") + dataSet.players[*best].GetDisplayName() + Format(" (%d)", pick.price) + " au lieu de " + name;
			}

		if (!kept.empty()) candidate.notes.push_back("Bouche-trous gardes pour l'effectif minimal (aucun joueur jouable du poste financable et utile) : " + kept + ".");
		if (replaced.empty()) return;
		candidate.notes.push_back("Bouche-trous remplaces par une tentative a la cote : " + replaced + ".");
		candidate.ids.clear();
		for (const WMPGSquadPick& pick : target.picks) candidate.ids.push_back(dataSet.players[pick.playerIndex].id);
		std::sort(candidate.ids.begin(), candidate.ids.end());
		const SimulationResult ideal = Simulate(dataSet, candidate.ids, m_lastReferences, side, gameweeks, simulations, 1);
		candidate.points = ideal.points;
		candidate.matches = ideal.matches;
		};
	if (useShortlist && optimalBids && dataSet.mercato.turn <= m_parameters.GetInt("fillers.lastTurn"))
		{
		const std::vector<AuctionWorld> worlds = DrawMarkets(input, competition, 32, 20261223u, winTies);
		std::vector<Candidate*> plans;
		for (std::size_t index = 0; index < candidates.size(); ++index)
			{
			plans.push_back(&candidates[index]);
			if (originals[index]) plans.push_back(&*originals[index]);
			}
		ParallelFor(plans.size(), threads, [&](std::size_t index) { replaceFillers(*plans[index], worlds); });
		endStage("bouche-trous");
		}

	// --- Joueurs qui partent tot -----------------------------------------------------------------------------
	// Un remplacant que presque personne n'achete sera sans doute encore libre au tour suivant. Un ou deux d'entre eux laissent
	// leur place a un meilleur joueur, plus dispute, tente a sa cote avec leurs credits. Gain = ecart d'objectif de l'effectif final
	// (tours de repli compris) + preference x chance de remporter la mise (un joueur vise a 15 % n'apporte presque rien) ; l'echange est choisi sur un lot de marches et doit aussi gagner sur un second.
	auto preferEarly = [&](Candidate& candidate, const std::vector<AuctionWorld>& search, const std::vector<AuctionWorld>& validation)
		{
		constexpr std::size_t MAXIMUM_SWAPS = 2, MAXIMUM_LEAVING = 5, MAXIMUM_ENTERING = 3;
		struct Swap { std::vector<std::size_t> leaving; std::size_t entering = 0; double promise = 0.0; };   // leaving : rangs dans picks.
		WMPGSquadPlan& target = candidate.plan;
		WMPGKnapsackSquadOptimizer completion = completionFor(*candidate.variant);
		const WMPGParameterSet& params = completion.GetParameters();
		WMPGMercatoDataSet drawn = dataSet;
		auto lineOf = [&](std::size_t player) { return WMPGPositionIndex(dataSet.players[player].position); };
		auto quotation = [&](std::size_t player) { return std::max(1, dataSet.players[player].quotation); };
		auto leaves = [](const Swap* swap, std::size_t slot) { return swap && std::find(swap->leaving.begin(), swap->leaving.end(), slot) != swap->leaving.end(); };
		auto winRate = [&](std::size_t p, int bid)
			{
			return double(std::count_if(validation.begin(), validation.end(), [&](const AuctionWorld& w) { return w.Wins(p, bid); })) / validation.size();
			};
		// Effectif final de chaque marche, avec ou sans l'echange.
		auto complete = [&](const AuctionWorld& world, const Swap* swap)
			{
			ThrowIfCancelled();
			std::vector<std::pair<std::size_t, int>> acquisitions;
			for (std::size_t i = 0; i < target.picks.size(); ++i)
				if (const WMPGSquadPick& pick = target.picks[i]; !pick.owned && !leaves(swap, i) && world.Wins(pick.playerIndex, pick.price))
					acquisitions.emplace_back(pick.playerIndex, pick.price);
			if (swap && world.Wins(swap->entering, quotation(swap->entering))) acquisitions.emplace_back(swap->entering, quotation(swap->entering));
			return CompleteMarket(input, completion, drawn, widerBids, world, acquisitions);
			};
		auto completeAll = [&](const std::vector<AuctionWorld>& worlds)
			{
			std::vector<WMPGSquadPlan> result;
			for (const AuctionWorld& world : worlds) result.push_back(complete(world, nullptr));
			return result;
			};
		// Gain moyen, preference comprise ; rien si l'echange rend impossible un effectif qui ne l'etait pas.
		auto gainOf = [&](const Swap& swap, const std::vector<AuctionWorld>& worlds, const std::vector<WMPGSquadPlan>& current) -> std::optional<double>
			{
			double gain = 0.0;
			for (std::size_t w = 0; w < worlds.size(); ++w)
				{
				const WMPGSquadPlan with = complete(worlds[w], &swap);
				if (!with.feasible && current[w].feasible) return std::nullopt;
				if (with.feasible && current[w].feasible) gain += (with.objective - current[w].objective) / worlds.size();
				}
			gain += earlyBonus(swap.entering) * winRate(swap.entering, quotation(swap.entering));
			for (const std::size_t slot : swap.leaving) gain -= earlyBonus(target.picks[slot].playerIndex) * winRate(target.picks[slot].playerIndex, target.picks[slot].price);
			return gain;
			};

		bool changed = false;
		for (std::size_t pass = 0; pass < MAXIMUM_SWAPS; ++pass)
			{
			// Remplacants (hors gardiens) les moins disputes de l'effectif vise.
			std::vector<std::size_t> slots;
			for (std::size_t i = 0; i < target.picks.size(); ++i)
				if (const WMPGSquadPick& pick = target.picks[i]; !pick.owned && !pick.starter && lineOf(pick.playerIndex) > 0) slots.push_back(i);
			std::stable_sort(slots.begin(), slots.end(), [&](std::size_t a, std::size_t b) { return goneRate[target.picks[a].playerIndex] < goneRate[target.picks[b].playerIndex]; });
			if (slots.size() > MAXIMUM_LEAVING) slots.resize(MAXIMUM_LEAVING);
			std::vector<std::vector<std::size_t>> groups;
			for (std::size_t a = 0; a < slots.size(); ++a)
				{
				groups.push_back({ slots[a] });
				for (std::size_t b = a + 1; b < slots.size(); ++b) groups.push_back({ slots[a], slots[b] });
				}

			std::vector<Swap> swaps;
			for (const auto& group : groups)
				{
				int credits = target.budget - target.totalCost;
				double bestScore = 0.0, highestRate = 0.0;
				std::array<int, WMPG_POSITION_COUNT> count{}, freed{};
				for (std::size_t i = 0; i < target.picks.size(); ++i)
					{
					const std::size_t p = target.picks[i].playerIndex;
					if (std::find(group.begin(), group.end(), i) == group.end()) { count[lineOf(p)]++; continue; }
					credits += target.picks[i].price;
					freed[lineOf(p)] += target.picks[i].price;
					bestScore = std::max(bestScore, input.evaluations[p].score);
					highestRate = std::max(highestRate, goneRate[p]);
					}
				std::vector<Swap> options;
				for (std::size_t p = 0; p < dataSet.players.size(); ++p)
					{
					// Meilleur et plus dispute que tous ceux qu'il remplace, financable a sa cote.
					const std::size_t line = lineOf(p);
					if (line == 0 || quotation(p) > credits || input.evaluations[p].score <= bestScore || goneRate[p] <= highestRate || !bettable(p, candidate.excluded)) continue;
					const std::string key(1, "GDMA"[line]);
					const int lineCap = params.GetInt("budget.maxCredits." + key);
					if (lineCap > 0 && target.spentByPosition[line] - freed[line] + quotation(p) > lineCap) continue;
					// MPG refuse un tour ou joueurs possedes + mises sont sous l'effectif minimal d'un poste.
					bool legal = count[line] + 1 <= dataSet.league.PositionMaximum(line, params.GetInt("squad.max." + key));
					for (std::size_t k = 0; k < count.size(); ++k) legal = legal && count[k] + (k == line ? 1 : 0) >= dataSet.league.minimumPlayers[k];
					int sameClub = 0;
					for (std::size_t i = 0; i < target.picks.size(); ++i)
						{
						if (target.picks[i].playerIndex == p) legal = false;
						if (std::find(group.begin(), group.end(), i) == group.end() && dataSet.players[target.picks[i].playerIndex].clubId == dataSet.players[p].clubId) sameClub++;
						}
					if (!legal || sameClub >= params.GetInt("club.maxPlayers")) continue;
					if (const double promise = (input.evaluations[p].score + earlyBonus(p)) * winRate(p, quotation(p)); promise > 0.0) options.push_back({ group, p, promise });
					}
				std::stable_sort(options.begin(), options.end(), [](const Swap& a, const Swap& b) { return a.promise > b.promise; });
				if (options.size() > MAXIMUM_ENTERING) options.resize(MAXIMUM_ENTERING);
				swaps.insert(swaps.end(), options.begin(), options.end());
				}
			if (swaps.empty()) break;

			const std::vector<WMPGSquadPlan> current = completeAll(search);
			const Swap* best = nullptr;
			double bestGain = 0.0;
			for (const Swap& swap : swaps)
				if (const auto gain = gainOf(swap, search, current); gain && *gain > bestGain) { bestGain = *gain; best = &swap; }
			if (!best) break;
			const auto confirmed = gainOf(*best, validation, completeAll(validation));
			if (!confirmed || *confirmed <= 0.0) break;

			std::string names;
			std::vector<WMPGSquadPick> picks;
			for (std::size_t i = 0; i < target.picks.size(); ++i)
				{
				const WMPGSquadPick& pick = target.picks[i];
				if (!leaves(best, i)) { picks.push_back(pick); continue; }
				names += (names.empty() ? "" : " et ") + dataSet.players[pick.playerIndex].GetDisplayName() + Format(" (%d)", pick.price);
				target.totalCost -= pick.price;
				target.spentByPosition[lineOf(pick.playerIndex)] -= pick.price;
				target.counts[lineOf(pick.playerIndex)]--;
				}
			WMPGSquadPick pick;
			pick.playerIndex = best->entering;
			pick.price = pick.maximum = quotation(pick.playerIndex);
			pick.market = MarketPrice(dataSet.players[pick.playerIndex], input.bids[pick.playerIndex]);
			pick.value = input.evaluations[pick.playerIndex].score;
			pick.winProbability = winRate(pick.playerIndex, pick.price);
			// A cote des remplacants de son poste.
			auto position = picks.end();
			for (auto it = picks.begin(); it != picks.end(); ++it)
				if (lineOf(it->playerIndex) <= lineOf(pick.playerIndex)) position = std::next(it);
			picks.insert(position, pick);
			target.picks = std::move(picks);
			target.totalCost += pick.price;
			target.spentByPosition[lineOf(pick.playerIndex)] += pick.price;
			target.counts[lineOf(pick.playerIndex)]++;
			candidate.notes.push_back(Format("Joueur qui part tot : %s (%d, achete a ce tour par un adversaire dans %.0f %% des cas) au lieu de %s ; objectif final, preference comprise : %+.2f.",
				dataSet.players[pick.playerIndex].GetDisplayName().c_str(), pick.price, 100.0 * goneRate[pick.playerIndex], names.c_str(), *confirmed));
			changed = true;
			}
		if (!changed) return;
		candidate.ids.clear();
		for (const WMPGSquadPick& pick : target.picks) candidate.ids.push_back(dataSet.players[pick.playerIndex].id);
		std::sort(candidate.ids.begin(), candidate.ids.end());
		const SimulationResult ideal = Simulate(dataSet, candidate.ids, m_lastReferences, side, gameweeks, simulations, 1);
		candidate.points = ideal.points;
		candidate.matches = ideal.matches;
		};
	if (earlyPreference > 0.0)
		{
		const std::vector<AuctionWorld> search = DrawMarkets(input, competition, 16, 20261224u, winTies);
		const std::vector<AuctionWorld> validation = DrawMarkets(input, competition, 64, 20261225u, winTies);
		std::vector<Candidate*> plans;
		for (std::size_t index = 0; index < candidates.size(); ++index)
			{
			plans.push_back(&candidates[index]);
			if (originals[index]) plans.push_back(&*originals[index]);
			}
		ParallelFor(plans.size(), threads, [&](std::size_t index) { preferEarly(*plans[index], search, validation); });
		endStage("joueurs qui partent tot");
		}

	// --- Credits non mises -----------------------------------------------------------------------------------
	// Les etapes precedentes comptent un credit economise pour un credit, quel que soit le tour. Plus le mercato avance, moins
	// il en reste pour le depenser : le reste est reparti sur les mises. Avant l'etape de risque, qui juge donc les mises proposees.
	auto spreadRemainder = [&](Candidate& candidate)
		{
		WMPGSquadPlan& target = candidate.plan;
		const int coachCount = dataSet.league.coachCount;
		const double playerShare = m_parameters.Get("bids.maxPlayerShare");
		const int playerCap = playerShare > 0.0 ? static_cast<int>(std::floor(playerShare * dataSet.mercato.remainingBudget)) : target.budget;
		WMPGJointBids::Limits limits{};
		for (std::size_t line = 0; line < WMPG_POSITION_COUNT; ++line)
			limits[line] = base.GetInt(std::string("budget.maxCredits.") + "GDMA"[line]);

		std::vector<WMPGJointBids::Target> targets;
		std::vector<WMPGSquadPick*> picks;
		WMPGJointBids::Prices prices;
		int rest = target.budget;
		for (WMPGSquadPick& pick : target.picks)
			if (!pick.owned) rest -= pick.price;
		if (rest <= 0) return;
		for (WMPGSquadPick& pick : target.picks)
			{
			if (pick.owned) continue;
			const WMPGPlayerProfile& player = dataSet.players[pick.playerIndex];
			const int floor = std::max(1, player.quotation);
			WMPGJointBids::Target t{ pick.playerIndex, WMPGPositionIndex(player.position), floor, std::max(pick.price, std::min(playerCap, pick.price + rest)), {} };
			const WMPGAuctionMarket market = player.auctionMarket && player.auctionMarket->Select(coachCount) ? *player.auctionMarket : SyntheticMarket(floor, pick.market);
			for (int bid = floor; bid <= t.cap; ++bid)
				t.probabilities.push_back(std::clamp(1.0 - competition * (1.0 - market.WinProbability(bid, dataSet.mercato.turn, coachCount, floor, winTies)), 0.0, 1.0));
			targets.push_back(std::move(t));
			picks.push_back(&pick);
			prices.push_back(pick.price);
			}

		const int left = WMPGJointBids::SpreadRemainder(targets, prices, rest, limits);
		if (left == rest) return;
		std::string raised;
		for (std::size_t i = 0; i < picks.size(); ++i)
			{
			WMPGSquadPick& pick = *picks[i];
			const int extra = prices[i] - pick.price;
			if (extra <= 0) continue;
			raised += (raised.empty() ? "" : ", ") + dataSet.players[pick.playerIndex].GetDisplayName() + Format(" (%d -> %d)", pick.price, prices[i]);
			pick.price = prices[i];
			pick.winProbability = targets[i].Chance(prices[i]);
			pick.maximum = std::max(pick.maximum, pick.price);
			target.totalCost += extra;
			target.spentByPosition[targets[i].line] += extra;
			}
		candidate.notes.push_back(Format("Credits non mises repartis (%d sur %d) : %s.", rest - left, rest, raised.c_str()));
		};
	if (const int first = m_parameters.GetInt("bids.spreadFromTurn"); useShortlist && optimalBids && first > 0 && dataSet.mercato.turn >= first)
		for (std::size_t index = 0; index < candidates.size(); ++index)
			{
			spreadRemainder(candidates[index]);
			if (originals[index]) spreadRemainder(*originals[index]);
			}

	// Arbitrage direct sur les points des effectifs reconstruits. Ne pas extrapoler
	// une pente unique depuis une autre formation ou depuis le seul effectif ideal.
	std::vector<std::string> riskNotes;
	if (assessRisk)
		{
		const int draws=m_parameters.GetInt("risk.draws");
		const int samples=std::min(draws,m_parameters.GetInt("risk.matches"));
		// Scenarios de match propres a chaque marche (choix de la compo, puis sa note), pris a tour de role dans
		// quelques blocs de la banque.
		const int matchSimulations=m_parameters.GetInt("risk.simulations");
		const int scenarioSlots=std::max(1,4096/(2*matchSimulations));
		const double aversion=m_parameters.Get("risk.aversion");
		const std::vector<AuctionWorld> worlds=DrawMarkets(input,competition,draws,20261215u, winTies);
		auto sharedCompletion=m_generator;
		{
		auto& config=sharedCompletion.GetParameters();
		config.Set("budget.unspent",saved.at("budget.unspent"));
		for (std::size_t k=0;k<WMPG_POSITION_COUNT;++k)
			config.Set(std::string("budget.maxShare.")+"GDMA"[k],1);
		}
		auto fallback=input.bids;
		for (std::size_t p=0;p<fallback.size();++p)
			if (fallback[p].affordable)
				fallback[p].target=fallback[p].maximum=MarketPrice(dataSet.players[p],fallback[p]);
		// Trois temps, chacun reparti sur tous les threads :
		//   1. pour chaque audit (candidat, et son plan initial s'il a ete modifie), les marches tires et l'effectif
		//      reconstruit de chacun ; les effectifs a rejouer en matchs sont mis en commun (meme effectif, meme
		//      marche : une seule simulation, partagee entre candidats) ;
		//   2. la simulation de chaque effectif distinct ;
		//   3. le bilan de chaque audit, puis le choix entre proposition et plan initial.
		// Chaque valeur est deterministe : le resultat ne depend ni de l'ordre ni du nombre de threads.
		struct Audit
			{
			Candidate* candidate = nullptr;
			std::size_t index = 0;          // Candidat d'origine.
			std::vector<int> wins;
			std::vector<int> squads;        // Par marche rejoue : effectif distinct (-1 : pas d'effectif complet).
			};
		std::vector<Audit> audits;
		for (std::size_t index=0;index<candidates.size();++index)
			{
			audits.push_back({&candidates[index],index,{},{}});
			if (originals[index]) audits.push_back({&*originals[index],index,{},{}});
			}
		std::mutex squadsMutex;
		std::map<std::pair<std::size_t,std::vector<std::string>>,int> squadIndex;
		std::vector<std::pair<std::size_t,std::vector<std::string>>> squads;
		ParallelFor(audits.size(),threads,[&](std::size_t a)
			{
			Audit& audit=audits[a];
			Candidate& candidate=*audit.candidate;
			auto completion=sharedCompletion;
			auto& config=completion.GetParameters();
			config.Set("formation.D",candidates[audit.index].variant->defenders);
			config.Set("formation.M",candidates[audit.index].variant->midfielders);
			config.Set("formation.A",candidates[audit.index].variant->attackers);
			auto drawn=dataSet;
			audit.wins.assign(candidate.plan.picks.size(),0);
			for (int d=0;d<draws;++d)
				{
				ThrowIfCancelled();
				const auto& w=worlds[d];
				std::vector<std::pair<std::size_t,int>> acquisitions;
				for (std::size_t i=0;i<audit.wins.size();++i)
					{
					const auto& pick=candidate.plan.picks[i];
					if (!pick.owned && w.Wins(pick.playerIndex,pick.price))
						{
						++audit.wins[i];
						acquisitions.emplace_back(pick.playerIndex,pick.price);
						}
					}
				const auto squad=CompleteMarket(input,completion,drawn,fallback,w,acquisitions);
				if (!squad.feasible) ++candidate.failures;
				if (d>=samples) continue;
				if (!squad.feasible) { audit.squads.push_back(-1); continue; }
				std::vector<std::string> ids;
				for (const auto& pick:squad.picks) ids.push_back(dataSet.players[pick.playerIndex].id);
				std::sort(ids.begin(),ids.end());
				// Equilibrer les references entre marches, identiques pour chaque strategie.
				auto key=std::make_pair(static_cast<std::size_t>(d),std::move(ids));
				std::lock_guard lock(squadsMutex);
				auto [it,inserted]=squadIndex.try_emplace(key,static_cast<int>(squads.size()));
				if (inserted) squads.push_back(std::move(key));
				audit.squads.push_back(it->second);
				}
			});
		std::vector<double> squadPoints(squads.size());
		ParallelFor(squads.size(),threads,[&](std::size_t s)
			{
			ThrowIfCancelled();
			const std::size_t market=squads[s].first;
			squadPoints[s]=Simulate(dataSet,squads[s].second,{m_lastReferences[market%m_lastReferences.size()]},side,gameweeks,matchSimulations,1,true,
				static_cast<int>(market%scenarioSlots)*2*matchSimulations).Average();
			});
		auto conclude=[&](Audit& audit)
			{
			Candidate& candidate=*audit.candidate;
			for (const int s:audit.squads) candidate.matchPoints.push_back(static_cast<float>(s>=0 ? squadPoints[s] : 0.0));
			for (std::size_t i=0;i<audit.wins.size();++i)
				if (!candidate.plan.picks[i].owned)
					{
					candidate.plan.picks[i].winProbability=double(audit.wins[i])/draws;
					candidate.expectedWins+=double(audit.wins[i])/draws;
					}
			double spend=0;
			for (const auto& pick:candidate.plan.picks)
				if (!pick.owned) spend+=pick.price*pick.winProbability;
			candidate.notes.push_back(Format("Audit avec budgets adverses : %.1f acquisitions, %.1f credits depenses au tour courant en moyenne.",candidate.expectedWins,spend));
			auto values=candidate.matchPoints;
			std::sort(values.begin(),values.end());
			const int tail=std::max(1,samples/10);
			const double mean=std::accumulate(values.begin(),values.end(),0.0)/samples;
			const double worst=std::accumulate(values.begin(),values.begin()+tail,0.0)/tail;
			candidate.penalty=candidate.Average()-mean+aversion*(mean-worst);
			candidate.lossShare=candidate.Average()>0 ? (candidate.Average()-mean)/candidate.Average() : 0;
			if (candidate.failures) candidate.notes.push_back(Format("%d marches sur %d sans effectif complet.",candidate.failures,draws));
			};
		for (Audit& audit:audits) conclude(audit);
		auto better=[](const Candidate& a,const Candidate& b)
			{
			return a.failures!=b.failures ? a.failures<b.failures : a.Score()>b.Score();
			};
		for (std::size_t index=0;index<candidates.size();++index)
			if (originals[index])
				{
				auto& candidate=candidates[index];
				auto& original=*originals[index];
				const double before=original.Score(),after=candidate.Score();
				const bool accept=better(candidate,original);
				if (!accept) candidate=std::move(original);
				candidate.notes.push_back(Format("Scores MPG ajustes : initial %.3f, proposition %.3f. %s",before,after,
					accept ? "Proposition retenue." : "Plan initial conserve."));
				}
		std::stable_sort(candidates.begin(),candidates.end(),better);
		endStage("risque");
		riskNotes.push_back(Format("%d marches communs, dont %d rejoues en matchs. Une reference par marche en rotation. Priorite au nombre minimal d'echecs puis aux points moyens (aversion %.2f).",draws,samples,aversion));
		}

	// --- Perte affichee, repli et mise maximale : aux mises definitives, apres le tour ------------------------
	// La perte utilisee plus haut (point de depart des mises) suppose les autres cibles acquises et le budget entier
	// redeployable. Ici chaque marche simule est joue deux fois, cible gagnee a sa mise puis perdue : les autres cibles
	// sont gagnees ou non selon leur mise, les stars achetees par les adversaires a ce tour ne sont plus des
	// remplacants, et les replis sont disputes au tour suivant. Un credit est valorise dans ce meme marche : une fois
	// les stars parties, il achete moins. Mesure : partir de ces pertes pour miser ne donne pas de meilleurs effectifs.
	auto updateLosses = [&](Candidate& candidate, std::vector<AuctionWorld> worlds)
		{
		WMPGSquadPlan& target = candidate.plan;
		WMPGKnapsackSquadOptimizer completion = completionFor(*candidate.variant);
		const WMPGParameterSet& params = completion.GetParameters();

		std::set<std::size_t> inSquad;
		for (const WMPGSquadPick& pick : target.picks) inSquad.insert(pick.playerIndex);

		WMPGMercatoDataSet drawn = dataSet, start = dataSet;
		const WMPGOptimizerInput startInput{ start, input.evaluations, widerBids, input.available };
		// Effectif final dans le marche w, la cible etant gagnee ou perdue d'office, avec `less` credits en moins.
		// L'issue naturelle d'un marche (cible non forcee) est commune a toutes les cibles : calculee une fois.
		std::vector<std::optional<WMPGSquadPlan>> natural(worlds.size());
		auto complete = [&](const WMPGSquadPick& subject, bool won, int less, std::size_t w)
			{
			AuctionWorld& world = worlds[w];
			const std::size_t player = subject.playerIndex;
			const bool unforced = less == 0 && won == world.Wins(player, subject.price) && (won || world.owner[player] >= 0);
			if (unforced && natural[w]) return *natural[w];
			std::vector<std::pair<std::size_t, int>> acquisitions;
			for (const WMPGSquadPick& pick : target.picks)
				if (!pick.owned && (&pick == &subject ? won : world.Wins(pick.playerIndex, pick.price)))
					acquisitions.emplace_back(pick.playerIndex, pick.price);
			start.mercato.remainingBudget = dataSet.mercato.remainingBudget - less;
			const bool wasAvailable = world.available[player];
			world.available[player] = false;
			WMPGSquadPlan squad = CompleteMarket(startInput, completion, drawn, widerBids, world, acquisitions);
			world.available[player] = wasAvailable;
			if (unforced) natural[w] = squad;
			return squad;
			};

		double creditValue = 0.0, creditCount = 0.0;
		std::vector<std::optional<double>> losses(target.picks.size());
		for (std::size_t i = 0; i < target.picks.size(); ++i)
			{
			WMPGSquadPick& pick = target.picks[i];
			if (pick.owned) continue;
			const auto position = dataSet.players[pick.playerIndex].position;
			const int less = std::max(1, pick.price / 2);
			double sum = 0.0;
			int count = 0;
			std::map<std::size_t, int> replacements;
			for (std::size_t w = 0; w < worlds.size(); ++w)
				{
				ThrowIfCancelled();
				const WMPGSquadPlan with = complete(pick, true, 0, w);
				const WMPGSquadPlan lost = complete(pick, false, 0, w);
				if (!with.feasible || !lost.feasible) continue;
				sum += with.objective - lost.objective;
				count++;
				// Remplacant : le meilleur joueur du poste qui n'entre dans l'effectif que si la cible est perdue.
				std::set<std::size_t> already = inSquad;
				for (const WMPGSquadPick& other : with.picks) already.insert(other.playerIndex);
				std::optional<std::size_t> newcomer;
				for (const WMPGSquadPick& other : lost.picks)
					if (!already.contains(other.playerIndex) && dataSet.players[other.playerIndex].position == position
						&& (!newcomer || input.evaluations[other.playerIndex].score > input.evaluations[*newcomer].score))
						newcomer = other.playerIndex;
				if (newcomer) replacements[*newcomer]++;
				// Valeur d'un credit : moyenne sur toutes les cibles, un marche sur deux suffit.
				if (w % 2 != 0) continue;
				const WMPGSquadPlan reduced = complete(pick, false, less, w);
				if (!reduced.feasible) continue;
				creditValue += std::max(0.0, lost.objective - reduced.objective);
				creditCount += less;
				}
			if (count > 0) losses[i] = std::max(0.0, sum / count);
			// Repli : le remplacant le plus frequent, donc un joueur souvent encore libre apres le tour.
			pick.fallback = static_cast<std::size_t>(-1);
			int most = 0;
			for (const auto& [player, times] : replacements)
				if (times > most) { most = times; pick.fallback = player; }
			}
		if (creditCount <= 0.0 || creditValue <= 0.0) return;

		const double perCredit = creditValue / creditCount;
		const double playerShare = m_parameters.Get("bids.maxPlayerShare");
		const int playerCap = playerShare > 0.0 ? static_cast<int>(std::floor(playerShare * dataSet.mercato.remainingBudget)) : target.budget;
		std::array<int, WMPG_POSITION_COUNT> lineBids = {};
		for (const WMPGSquadPick& pick : target.picks)
			if (!pick.owned) lineBids[WMPGPositionIndex(dataSet.players[pick.playerIndex].position)] += pick.price;
		for (std::size_t i = 0; i < target.picks.size(); ++i)
			{
			WMPGSquadPick& pick = target.picks[i];
			if (!losses[i]) continue;
			pick.lossCredits = std::min(*losses[i] / perCredit, static_cast<double>(dataSet.mercato.remainingBudget));
			// Mise maximale : au plus la mise + la perte (au-dela mieux vaut le perdre), sans toucher aux autres mises.
			const std::size_t line = WMPGPositionIndex(dataSet.players[pick.playerIndex].position);
			int headroom = target.budget - target.totalCost;
			if (const int lineCap = params.GetInt(std::string("budget.maxCredits.") + "GDMA"[line]); lineCap > 0)
				headroom = std::min(headroom, lineCap - lineBids[line]);
			pick.maximum = std::max(pick.price, std::min({ playerCap, pick.price + headroom, static_cast<int>(std::floor(pick.price + pick.lossCredits)) }));
			}
		};
	if (lossDraws > 0)
		{
		const std::vector<AuctionWorld> worlds = DrawMarkets(input, competition, lossDraws, 20261222u, winTies);
		ParallelFor(candidates.size(), threads, [&](std::size_t index) { updateLosses(candidates[index], worlds); });
		endStage("pertes");
		}

	// --- Chances de gagner selon la mise (infobulle) ----------------------------------------------------------
	// Formule fermee (1 - r + r F(b))^((N-1)/N), egalites selon bids.early, et non la frequence sur les marches simules (bruitee,
	// et relevee par les budgets adverses). La chance affichee est lue sur cette courbe. Elle va de la
	// cote a la mise qui gagne presque toujours (10 credits au moins), et au moins jusqu'a la mise maximale.
	if (useShortlist && optimalBids)
		for (Candidate& candidate : candidates)
			for (WMPGSquadPick& pick : candidate.plan.picks)
				{
				if (pick.owned) continue;
				const WMPGPlayerProfile& player = dataSet.players[pick.playerIndex];
				const int coachCount = dataSet.league.coachCount;
				const int floor = std::max(1, player.quotation);
				const WMPGAuctionMarket market = player.auctionMarket && player.auctionMarket->Select(coachCount) ? *player.auctionMarket : SyntheticMarket(floor, pick.market);
				auto chance = [&](int bid)
					{
					return std::clamp(1.0 - competition * (1.0 - market.WinProbability(bid, std::max(1, dataSet.mercato.turn), coachCount, floor, winTies)), 0.0, 1.0);
					};
				const int shown = std::max(pick.price, pick.maximum);
				const int last = std::max(shown, dataSet.mercato.remainingBudget);
				pick.winCurve.clear();
				for (int bid = floor; bid <= last; ++bid)
					{
					pick.winCurve.push_back(chance(bid));
					if (bid >= shown && bid >= floor + 10 && pick.winCurve.back() >= 0.98) break;
					}
				if (pick.price >= floor) pick.winProbability = pick.winCurve[static_cast<std::size_t>(pick.price - floor)];
				}

	std::pair<double, double> winnerBids = candidates.front().bidResult;
	winnerCapNotes = candidates.front().notes;

	// --- Resultat : le meilleur candidat, et chaque candidat consultable ------------------
	WMPGSquadPlan plan = candidates.front().plan;
	if (assessRisk)
		plan.messages.push_back(Format("Effectif retenu : %s (%.3f pts de match par journee simulee si toutes les encheres sont remportees, %.3f en tenant compte des encheres perdues).",
			candidates.front().label.c_str(), candidates.front().Average(), candidates.front().Score()));
	else
		plan.messages.push_back(Format("Effectif retenu : %s (%.3f pts de match par journee simulee).", candidates.front().label.c_str(), candidates.front().Average()));
	for (const std::string& note : riskNotes) plan.messages.push_back(note);
	plan.messages.push_back(Format("Formations comparees sur %d journee(s) contre les effectifs %s, %d simulations par match.", gameweeks, referenceLabels.c_str(), simulations));
	{
	int known = 0;
	for (int g = 0; g < gameweeks; ++g)
		known += dataSet.league.homeByGameweek.contains(dataSet.league.firstGameweek + g) ? 1 : 0;
	const char* sideLabel = side == Side::Home ? "toujours a domicile" : side == Side::Away ? "toujours a l'exterieur"
		: known == gameweeks ? "calendrier MPG" : known > 0 ? "calendrier MPG partiel, sinon alterne" : "domicile et exterieur alternes";
	plan.messages.push_back(Format("Terrain : %s ; egalites de note : %s.", sideLabel,
		dataSet.tournament || dataSet.league.oneWay ? "l'attaquant passe (aller simple / tournoi)" : "l'equipe a domicile"));
	}

	// Bruit d'un ecart avec le premier : marches communs (encheres et matchs), sinon simulation des matchs seule.
	auto margin = [&](const Candidate& candidate)
		{
		const auto& first = candidates.front().matchPoints;
		const std::size_t n = std::min(first.size(), candidate.matchPoints.size());
		if (n < 2) return noise;
		double sum = 0.0, squares = 0.0;
		for (std::size_t i = 0; i < n; ++i)
			{
			const double gap = first[i] - candidate.matchPoints[i];
			sum += gap;
			squares += gap * gap;
			}
		return 1.96 * std::sqrt(std::max(0.0, squares - sum * sum / n) / (n - 1) / n);
		};
	for (const Candidate& candidate : candidates)
		{
		WMPGSquadAlternative alternative;
		alternative.label = candidate.label;
		alternative.points = candidate.Score();
		alternative.idealPoints = candidate.Average();
		alternative.expectedWins = candidate.expectedWins;
		alternative.lossShare = candidate.lossShare;
		if (!candidate.matchPoints.empty()) alternative.distribution.Set(candidate.matchPoints);
		for (const WMPGSquadPick& pick : candidate.plan.picks) alternative.targets += pick.owned ? 0 : 1;
		alternative.tie = candidate.failures==candidates.front().failures && (&candidate == &candidates.front() || candidates.front().Score() - candidate.Score() < margin(candidate));
		alternative.picks = candidate.plan.picks;
		alternative.counts = candidate.plan.counts;
		alternative.spentByPosition = candidate.plan.spentByPosition;
		alternative.totalCost = candidate.plan.totalCost;
		alternative.budget = candidate.plan.budget;
		alternative.expectedStarterGoals = candidate.plan.expectedStarterGoals;
		plan.alternatives.push_back(std::move(alternative));
		}

	if (useShortlist)
		{
		// Shortlist par poste (independante de la formation).
		const char* positionNames[WMPG_POSITION_COUNT] = { "G", "D", "M", "A" };
		const Variant& variant = *candidates.front().variant;
		const std::array<int, WMPG_POSITION_COUNT> starters = { 1, variant.defenders, variant.midfielders, variant.attackers };

		plan.messages.push_back(Format("Shortlist (tolerance %.0f %%, prix de marche estime) :", m_parameters.Get("shortlist.tolerance") * 100.0));
		for (std::size_t position = 0; position < WMPG_POSITION_COUNT; ++position)
			{
			std::string line = Format("  %s : %d titulaire(s) parmi %zu :", positionNames[position], std::min(starters[position], 5), shortlist[position].size());
			for (std::size_t i = 0; i < shortlist[position].size() && i < 25; ++i)
				line += Format(" %s (%d)%s", dataSet.players[shortlist[position][i]].GetDisplayName().c_str(), marketBids[shortlist[position][i]].target, i + 1 < shortlist[position].size() ? "," : "");
			plan.messages.push_back(line);
			}

		if (!optimalBids)
		plan.messages.push_back(Format("Mises : prix de marche + %.0f %% de la perte si la cible nous echappe (1 credit = %.2f d'objectif%s).",
			m_parameters.Get("bids.lossShare") * 100.0, winnerBids.first, winnerBids.second < 1.0 ? Format(", surencheres reduites a %.0f %% faute de budget", winnerBids.second * 100.0).c_str() : ""));
		for (const std::string& note : winnerCapNotes)
			plan.messages.push_back("  " + note);
		}

	const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
	plan.messages.push_back(assessRisk ? std::string("= : a egalite avec le premier (ecart inferieur a sa marge d'erreur a 95 % sur les marches rejoues).")
		: Format("= : a egalite avec le premier (ecart inferieur au bruit de simulation, %.3f pt).", noise));
	plan.messages.push_back(Format("%zu candidats evalues en %.1f s.", candidates.size(), seconds));
	{
	std::string line = Format("Temps par etape (%d thread(s)) :", threads);
	for (std::size_t i = 0; i < stageTimes.size(); ++i)
		line += Format("%s %s %.1f s", i ? "," : "", stageTimes[i].first, stageTimes[i].second);
	plan.messages.push_back(line + ".");
	}
	return plan;
	}
