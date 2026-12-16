#include "WMPGSimulatedSquadOptimizer.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <functional>
#include <map>
#include <random>
#include <set>
#include <stdexcept>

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
		double points = 0.0;
		double matches = 0.0;

		// Mises et risque des encheres (ligues).
		std::vector<std::string> notes;
		std::pair<double, double> bidResult = { 0.0, 1.0 };
		double expectedWins = 0.0;
		double expectedLoss = 0.0;   // Objectif perdu en moyenne (encheres perdues, joueurs partis).
		double tailLoss = 0.0;       // Moyenne des 10 % pires tirages.
		double penalty = 0.0;        // En points de match par journee.
		double lossShare = 0.0;      // expectedLoss en part de la note de l'effectif complet.
		std::vector<double> outcomeLosses;   // Perte de chaque issue des encheres (objectif).
		double lossScale = 0.0;              // Objectif perdu -> points de match par journee.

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

	m_parameters.AddFloat("bids.maxPlayerShare", "Mise max sur un joueur (part du budget)", 0.0, 0.0, 1.0,
		"Garde-fou : aucune mise ne depasse cette part du budget restant (0 : pas de limite). Limite une cible dont la valeur est surestimee "
		"(petits echantillons, ex. debut de Ligue des champions) et preserve le pouvoir de mise sur le reste de l'effectif.");
	m_parameters.AddFloat("bids.competition", "Multiplicateur de concurrence", 1.0, 0.5, 2.0,
		"Multiplie les taux d'achat MPGStats (chance qu'un adversaire achete le joueur a ce tour) : au-dessus de 1, on se croit moins seul sur chaque joueur.");
	m_parameters.AddInt("bids.lossDraws", "Tirages pour la perte", 20, 0, 200,
		"Perte si une cible nous echappe = moyenne sur ce nombre de tirages ou ses remplacants ont pu etre achetes par un adversaire "
		"au meme tour (taux d'achat MPGStats). 0 : remplacants supposes toujours disponibles.");

	m_parameters.SetCurrentGroup("Risque des encheres");
	m_parameters.AddBool("risk.enabled", "Tenir compte des encheres perdues", true,
		"Chaque effectif candidat est rejoue sur des issues de mercato tirees au hasard : chaque cible remportee avec sa chance (MPGStats), "
		"les autres joueurs partis chez un adversaire avec leur taux d'achat au tour, l'effectif complete avec les credits rendus. "
		"Le classement retire la note perdue en moyenne.");
	m_parameters.AddInt("risk.draws", "Issues tirees", 100, 20, 1000, "Issues de mercato tirees par effectif candidat.");
	m_parameters.AddFloat("risk.aversion", "Aversion au risque", 0.0, 0.0, 2.0,
		"Penalite supplementaire = ce coefficient x (perte moyenne des 10 % pires issues - perte moyenne). 0 : seule l'esperance compte "
		"(a augmenter si on est favori d'une ligue ou seule la premiere place compte).");
	}

WMPGSimulatedSquadOptimizer::SimulationResult WMPGSimulatedSquadOptimizer::Simulate(const WMPGMercatoDataSet& dataSet, const std::vector<std::string>& squad,
	const std::vector<Reference>& references, Side side, int gameweeks, int simulations)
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

	SimulationResult result;
	for (const Reference& reference : references)
		for (const Match& match : matches)
			{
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
			lineupInput.simulations = simulations;
			const WMPGLineupPlan lineup = m_lineupOptimizer.Optimize(lineupInput);
			ThrowIfCancelled();   // Plan d'un calcul interrompu : incomplet.
			if (!lineup.valid) continue;

			result.points += match.weight * lineup.evaluation.expectedPoints;
			result.matches += match.weight;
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

	const WMPGOptimizerInput marketInput{ dataSet, input.evaluations, marketBids, input.available };

	std::vector<Candidate> candidates;
	for (const Variant& variant : VARIANTS)
		{
		const bool hybrid = variant.defenders + variant.midfielders + variant.attackers > 10;
		if (hybrid && !m_parameters.GetBool("hybrids")) continue;

		base.Set("formation.D", variant.defenders);
		base.Set("formation.M", variant.midfielders);
		base.Set("formation.A", variant.attackers);
		// Une defense a 4 ou 5 titulaires a besoin de plus de budget que la part prevue pour 3.
		base.Set("budget.maxShare.D", std::min(1.0, saved.at("budget.maxShare.D") * variant.defenders / 3.0));

		WMPGSquadPlan plan = m_generator.Optimize(marketInput);
		if (!plan.feasible) continue;

		std::vector<std::string> ids;
		for (const WMPGSquadPick& pick : plan.picks)
			ids.push_back(dataSet.players[pick.playerIndex].id);
		std::sort(ids.begin(), ids.end());

		const auto duplicate = std::find_if(candidates.begin(), candidates.end(), [&](const Candidate& c) { return c.ids == ids; });
		if (duplicate != candidates.end())
			{
			duplicate->label += std::string(", ") + variant.label;
			continue;
			}

		candidates.push_back({ variant.label, &variant, std::move(plan), std::move(ids) });
		}

	if (candidates.empty())
		{
		WMPGSquadPlan plan;
		plan.messages.push_back("Aucun effectif candidat ne respecte les contraintes.");
		return plan;
		}

	// --- 2. Effectifs de reference : les familles 3-4-3, 4-3-3 et 5-3-2 ----------
	std::vector<const Candidate*> references;
	for (const char* family : { "3-4-3", "4-3-3", "5-3-2" })
		for (const Candidate& candidate : candidates)
			if (candidate.label.find(family) != std::string::npos && candidate.label.find("polyvalent") != 0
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

	for (Candidate& candidate : candidates)
		{
		const SimulationResult result = Simulate(dataSet, candidate.ids, m_lastReferences, side, gameweeks, simulations);
		candidate.points = result.points;
		candidate.matches = result.matches;
		}

	std::sort(candidates.begin(), candidates.end(), [](const Candidate& a, const Candidate& b) { return a.Average() > b.Average(); });

	// Bruit de simulation : ecart-type d'un match MPG ~1,3 point, sur simulations x matchs tirages. Seuil d'egalite
	// = 2 ecarts-types de la difference de deux moyennes independantes : 2 x 1,3 x racine(2 / tirages).
	const double noise = 2.0 * 1.3 * std::sqrt(2.0 / std::max(1.0, simulations * std::max(1.0, candidates.front().matches)));

	// --- Mises (ligues) : prix de marche + part de la perte si la cible nous echappe ---------
	// Calculees pour chaque candidat, pour pouvoir afficher l'effectif et les mises de chacun.
	std::vector<std::string> capNotes, winnerCapNotes;
	const bool optimalBids = m_parameters.GetBool("bids.optimal");

	// Chance qu'un joueur que l'on ne vise pas soit achete par un adversaire a ce tour (MPGStats ; inconnu : rarement achete) :
	// taux d'achat du tour / part des ligues ou il etait encore libre, x bids.competition, borne a [0, 1] (5 % si inconnu).
	const double competition = m_parameters.Get("bids.competition");
	std::vector<double> goneRate(dataSet.players.size(), 0.05);
	{
	const int coachCount = dataSet.league.coachCount;
	const int turn = std::clamp(dataSet.mercato.turn, 1, 3);
	for (std::size_t p = 0; p < dataSet.players.size(); ++p)
		if (const auto& market = dataSet.players[p].auctionMarket)
			if (const WMPGAuctionMarket::Sample* sample = market->Select(coachCount))
				{
				double earlier = 0.0;
				for (int i = 0; i < turn - 1; ++i) earlier += sample->buyRate[i];
				goneRate[p] = std::clamp(competition * sample->buyRate[turn - 1] / std::max(0.05, 1.0 - earlier), 0.0, 1.0);
				}
	}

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

	auto applyBids = [&](WMPGSquadPlan& target, const Variant& variant) -> std::pair<double, double>
		{
		base.Set("formation.D", variant.defenders);
		base.Set("formation.M", variant.midfielders);
		base.Set("formation.A", variant.attackers);
		base.Set("budget.maxShare.D", std::min(1.0, saved.at("budget.maxShare.D") * variant.defenders / 3.0));

		const double reference = m_generator.Optimize(marketInput).objective;

		// Valeur d'un credit : objectif perdu avec 10 % de budget en moins. La reserve est bornee par le parametre
		// budget.unspent (200 au plus) : on divise par la baisse de budget reellement appliquee.
		const double unspent = base.Get("budget.unspent");
		const int cut = std::max(1, static_cast<int>(dataSet.mercato.remainingBudget / 10));
		base.Set("budget.unspent", unspent + cut);
		const double appliedCut = base.Get("budget.unspent") - unspent;
		const WMPGSquadPlan poorer = m_generator.Optimize(marketInput);
		base.Set("budget.unspent", unspent);
		const double perCredit = appliedCut > 0.0 && poorer.feasible && reference > poorer.objective ? (reference - poorer.objective) / appliedCut : 0.0;

		std::set<std::size_t> inSquad;
		for (const WMPGSquadPick& pick : target.picks) inSquad.insert(pick.playerIndex);

		// Perte si chaque cible nous echappe : l'effectif est reconstruit sans elle.
		for (WMPGSquadPick& pick : target.picks)
			{
			if (pick.owned) continue;
			ThrowIfCancelled();
			pick.market = pick.price;

			std::vector<WMPGBidRange> without = marketBids;
			without[pick.playerIndex].affordable = false;
			const WMPGSquadPlan replanned = m_generator.Optimize({ dataSet, input.evaluations, without, input.available });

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
					WMPGSquadPlan drawn = m_generator.Optimize({ dataSet, input.evaluations, without, available });
					if (!drawn.feasible)
						{
						std::vector<WMPGBidRange> wider = widerBids;
						wider[pick.playerIndex].affordable = false;
						drawn = m_generator.Optimize({ dataSet, input.evaluations, wider, available });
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
					t.chance.push_back(std::max(0.0, 1.0 - competition * (1.0 - market.WinProbability(b, turn, coachCount))));
				targets.push_back(std::move(t));
				}

			std::array<int, WMPG_POSITION_COUNT> lineCap = {};
			for (std::size_t line = 0; line < WMPG_POSITION_COUNT; ++line)
				lineCap[line] = base.GetInt(std::string("budget.maxCredits.") + "GDMA"[line]);

			std::vector<int> bids(targets.size());
			auto bestBid = [&](const Target& t, double penalty)
				{
				int best = t.low;
				double bestScore = -1e300;
				for (std::size_t k = 0; k < t.chance.size(); ++k)
					{
					const int b = t.low + static_cast<int>(k);
					const double score = t.chance[k] * (t.value - b) - penalty * b;
					if (score > bestScore + 1e-12) { bestScore = score; best = b; }
					}
				return best;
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
			lineCap[position] = base.GetInt(std::string("budget.maxCredits.") + "GDMA"[position]);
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
		for (Candidate& candidate : candidates)
			{
			candidate.bidResult = applyBids(candidate.plan, *candidate.variant);
			candidate.notes = capNotes;
			}

	// --- Risque des encheres : issues de mercato tirees au hasard ------------------------
	// On ne remporte pas toutes ses mises : chaque cible est gagnee avec sa chance, les credits des encheres perdues
	// reviennent, et l'effectif est complete au tour suivant parmi les joueurs de la shortlist encore libres (chacun a pu
	// partir chez un adversaire avec son taux d'achat au tour). La note perdue est convertie en points de match.
	std::vector<std::string> riskNotes;
	const bool assessRisk = useShortlist && optimalBids && m_parameters.GetBool("risk.enabled");
	if (assessRisk)
		{
		const int draws = m_parameters.GetInt("risk.draws");
		const double aversion = m_parameters.Get("risk.aversion");

		// Copie modifiable : joueurs possedes et budget changent a chaque tirage.
		WMPGMercatoDataSet drawn = dataSet;
		const WMPGMercatoState initialState = dataSet.mercato;
		const double reservedUnspent = base.Get("budget.unspent");
		base.Set("budget.unspent", saved.at("budget.unspent"));
		std::array<double, WMPG_POSITION_COUNT> savedShares = {};
		for (std::size_t line = 0; line < WMPG_POSITION_COUNT; ++line)
			{
			const std::string key = std::string("budget.maxShare.") + "GDMA"[line];
			savedShares[line] = base.Get(key);
			base.Set(key, 1.0);
			}

		// Au tour suivant, tout joueur encore libre peut etre achete (pas seulement la shortlist), au prix de marche.
		std::vector<WMPGBidRange> fallbackBids = input.bids;
		for (std::size_t p = 0; p < fallbackBids.size(); ++p)
			if (fallbackBids[p].affordable)
				fallbackBids[p].target = fallbackBids[p].maximum = MarketPrice(dataSet.players[p], input.bids[p]);

		struct Outcome { double loss; std::vector<std::string> ids; };
		auto squadIds = [&](const WMPGSquadPlan& squad)
			{
			std::vector<std::string> ids;
			for (const WMPGSquadPick& pick : squad.picks) ids.push_back(dataSet.players[pick.playerIndex].id);
			std::sort(ids.begin(), ids.end());
			return ids;
			};
		auto replan = [&](const Candidate& candidate, const std::vector<bool>& won, const std::vector<bool>& available)
			{
			drawn.mercato = initialState;
			std::size_t k = 0;
			for (const WMPGSquadPick& pick : candidate.plan.picks)
				{
				if (pick.owned) continue;
				if (won[k++])
					{
					drawn.mercato.ownedPlayers.push_back({ dataSet.players[pick.playerIndex].id, pick.price });
					drawn.mercato.remainingBudget -= pick.price;
					}
				}
			return m_generator.Optimize({ drawn, input.evaluations, fallbackBids, available });
			};

		std::vector<std::vector<Outcome>> outcomes(candidates.size());
		std::vector<WMPGSquadPlan> complete(candidates.size());
		for (std::size_t c = 0; c < candidates.size(); ++c)
			{
			Candidate& candidate = candidates[c];
			const Variant& variant = *candidate.variant;
			base.Set("formation.D", variant.defenders);
			base.Set("formation.M", variant.midfielders);
			base.Set("formation.A", variant.attackers);
			// Parts de budget par poste relachees : elles orientent le mercato initial, mais un effectif a completer apres des encheres
			// perdues doit pouvoir mettre ses credits rendus la ou il manque des joueurs (plafonds de ligne conserves).

			std::vector<std::size_t> targets;
			std::set<std::size_t> inSquad;
			for (const WMPGSquadPick& pick : candidate.plan.picks)
				{
				inSquad.insert(pick.playerIndex);
				if (!pick.owned) targets.push_back(pick.playerIndex);
				}

			// Reference : toutes les encheres remportees.
			complete[c] = replan(candidate, std::vector<bool>(targets.size(), true), input.available);
			if (!complete[c].feasible) continue;

			// Memes tirages pour tous les candidats (nombres aleatoires communs) : les ecarts viennent des effectifs.
			std::mt19937 random(20261215);
			std::uniform_real_distribution<double> uniform(0.0, 1.0);
			int infeasible = 0;
			for (int d = 0; d < draws; ++d)
				{
				ThrowIfCancelled();
				std::vector<double> u(dataSet.players.size());
				for (double& value : u) value = uniform(random);

				std::vector<bool> available = input.available;
				std::vector<bool> won(targets.size());
				std::size_t k = 0;
				for (const WMPGSquadPick& pick : candidate.plan.picks)
					{
					if (pick.owned) continue;
					won[k] = u[pick.playerIndex] < pick.winProbability;
					if (!won[k]) available[pick.playerIndex] = false;
					candidate.expectedWins += won[k] ? 1.0 / draws : 0.0;
					k++;
					}
				for (std::size_t p = 0; p < available.size(); ++p)
					if (available[p] && !inSquad.contains(p) && u[p] < goneRate[p])
						available[p] = false;

				const WMPGSquadPlan result = replan(candidate, won, available);
				if (!result.feasible) { infeasible++; continue; }
				outcomes[c].push_back({ complete[c].objective - result.objective, squadIds(result) });
				}

			// Issue impossible (effectif minimal hors d'atteinte) : comptee comme la pire issue possible observee.
			if (!outcomes[c].empty())
				{
				double worst = 0.0;
				for (const Outcome& outcome : outcomes[c]) worst = std::max(worst, outcome.loss);
				for (int i = 0; i < infeasible; ++i) outcomes[c].push_back({ worst, {} });
				}
			std::sort(outcomes[c].begin(), outcomes[c].end(), [](const Outcome& a, const Outcome& b) { return a.loss < b.loss; });

			double sum = 0.0, tail = 0.0;
			const std::size_t tailCount = std::max<std::size_t>(1, outcomes[c].size() / 10);
			for (std::size_t i = 0; i < outcomes[c].size(); ++i)
				{
				sum += outcomes[c][i].loss;
				if (i + tailCount >= outcomes[c].size()) tail += outcomes[c][i].loss;
				}
			candidate.expectedLoss = outcomes[c].empty() ? 0.0 : sum / outcomes[c].size();
			candidate.tailLoss = outcomes[c].empty() ? 0.0 : tail / tailCount;
			for (const Outcome& outcome : outcomes[c]) candidate.outcomeLosses.push_back(outcome.loss);
			if (infeasible > 0)
				candidate.notes.push_back(Format("%d issue(s) sur %d sans effectif complet possible (comptees comme la pire).", infeasible, draws));
			}
		base.Set("budget.unspent", reservedUnspent);
		for (std::size_t line = 0; line < WMPG_POSITION_COUNT; ++line)
			base.Set(std::string("budget.maxShare.") + "GDMA"[line], savedShares[line]);

		// Conversion note -> points de match, mesuree sur le premier candidat : effectif complet, issue mediane et
		// issue du 9e decile rejoues en simulation. En part de la note de l'effectif complet : l'echelle de la note
		// differe d'une formation a l'autre (un effectif polyvalent est note sur deux formations).
		double pointsPerShare = 0.0;
		const std::size_t front = 0;
		std::vector<const Outcome*> valid;
		for (const Outcome& outcome : outcomes[front]) if (!outcome.ids.empty()) valid.push_back(&outcome);
		if (complete[front].feasible && valid.size() >= 10)
			{
			const Outcome& median = *valid[valid.size() / 2];
			const Outcome& bad = *valid[valid.size() * 9 / 10];
			const double full = Simulate(dataSet, squadIds(complete[front]), m_lastReferences, side, gameweeks, simulations).Average();
			const double middle = Simulate(dataSet, median.ids, m_lastReferences, side, gameweeks, simulations).Average();
			const double low = Simulate(dataSet, bad.ids, m_lastReferences, side, gameweeks, simulations).Average();
			const double lost = (median.loss + bad.loss) / std::max(1.0, complete[front].objective);
			if (lost > 1e-6)
				pointsPerShare = std::max(0.0, ((full - middle) + (full - low)) / lost);
			riskNotes.push_back(Format("Risque des encheres (%d issues tirees par effectif) : pour %s, effectif complet %.3f pts, issue mediane %.3f, 9e decile %.3f "
				"(1 %% de la note = %.3f pt de match).", draws, candidates[front].label.c_str(), full, middle, low, pointsPerShare / 100.0));
			}
		else
			riskNotes.push_back("Risque des encheres : conversion en points impossible (trop peu d'issues), classement inchange.");

		for (std::size_t c = 0; c < candidates.size(); ++c)
			{
			Candidate& candidate = candidates[c];
			const double scale = pointsPerShare / std::max(1.0, complete[c].objective);
			candidate.lossShare = candidate.expectedLoss / std::max(1.0, complete[c].objective);
			candidate.lossScale = scale;
			candidate.penalty = scale * (candidate.expectedLoss + aversion * std::max(0.0, candidate.tailLoss - candidate.expectedLoss));
			}

		std::stable_sort(candidates.begin(), candidates.end(), [](const Candidate& a, const Candidate& b) { return a.Score() > b.Score(); });
		if (aversion > 0.0)
			riskNotes.push_back(Format("Aversion au risque %.2f : penalite = perte moyenne + %.2f x (perte des 10 %% pires issues - perte moyenne).", aversion, aversion));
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

	for (const Candidate& candidate : candidates)
		{
		WMPGSquadAlternative alternative;
		alternative.label = candidate.label;
		alternative.points = candidate.Score();
		alternative.idealPoints = candidate.Average();
		alternative.expectedWins = candidate.expectedWins;
		alternative.lossShare = candidate.lossShare;
		if (!candidate.outcomeLosses.empty() && candidate.lossScale > 0.0)
			{
			std::vector<float> values;
			for (const double loss : candidate.outcomeLosses) values.push_back(static_cast<float>(candidate.Average() - candidate.lossScale * loss));
			alternative.distribution.Set(std::move(values));
			}
		for (const WMPGSquadPick& pick : candidate.plan.picks) alternative.targets += pick.owned ? 0 : 1;
		alternative.tie = candidates.front().Score() - candidate.Score() < noise;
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
	plan.messages.push_back(Format("= : a egalite avec le premier (ecart inferieur au bruit de simulation, %.3f pt).", noise));
	plan.messages.push_back(Format("%zu candidats evalues en %.1f s.", candidates.size(), seconds));
	return plan;
	}
