#include "WMPGMercatoEngine.h"

#include "WMPGJsonWriter.h"
#include "WMPGKnapsackSquadOptimizer.h"
#include "WMPGMonteCarloLineupOptimizer.h"
#include "WMPGSimulatedSquadOptimizer.h"
#include "WMPGValuePricingModel.h"
#include "WMPGMatchPointsEvaluator.h"
#include "WMPGWeightedEvaluator.h"

#include <WUJson.h>

#include <algorithm>
#include <chrono>
#include <fstream>
#include <map>
#include <set>
#include <sstream>

namespace
	{
	// 2 : evaluateur "points de match attendus" par defaut. 3 : optimiseur "formations simulees" par defaut.
	// 4 : previsions de l'optimiseur de compo recalibrees par backtest (--modeltest).
	// 5 : plafonds d'effectif par poste releves (squad.max.D / M / A).
	constexpr int SETTINGS_VERSION = 5;

	template <typename Module>
	void WriteModules(WMPGJsonWriter& writer, const char* prefix, WMPGModuleList<Module>& modules)
		{
		for (std::size_t i = 0; i < modules.Count(); ++i)
			{
			writer.Key(std::string(prefix) + "." + modules.At(i).GetId());
			modules.At(i).GetParameters().WriteJson(writer);
			}
		}

	template <typename Module>
	void ReadModules(const Water::WUJson& json, const char* prefix, WMPGModuleList<Module>& modules)
		{
		for (std::size_t i = 0; i < modules.Count(); ++i)
			modules.At(i).GetParameters().ReadJson(json.Get(std::string(prefix) + "." + modules.At(i).GetId()));
		}
	}

WMPGMercatoEngine::WMPGMercatoEngine()
	{
	// Modules disponibles. Le premier de chaque liste est selectionne par defaut.
	// Ajouter ici les futures versions (ex : WMPGWeightedEvaluatorV2).
	m_evaluators.Add(std::make_unique<WMPGMatchPointsEvaluator>());
	m_evaluators.Add(std::make_unique<WMPGWeightedEvaluator>());
	m_pricingModels.Add(std::make_unique<WMPGValuePricingModel>());
	auto knapsack = std::make_unique<WMPGKnapsackSquadOptimizer>();
	auto lineup = std::make_unique<WMPGMonteCarloLineupOptimizer>();
	WMPGSquadOptimizer& baseOptimizer = *knapsack;
	WMPGLineupOptimizer& lineupOptimizer = *lineup;
	// Par defaut : effectifs candidats departages par simulation de matchs (s'appuie sur le sac a dos).
	m_optimizers.Add(std::make_unique<WMPGSimulatedSquadOptimizer>(baseOptimizer, lineupOptimizer));
	m_optimizers.Add(std::move(knapsack));
	m_lineupOptimizers.Add(std::move(lineup));
	}

void WMPGMercatoEngine::SetDataSet(WMPGMercatoDataSet dataSet)
	{
	m_dataSet = std::move(dataSet);
	m_loadedLeague = m_dataSet.league;
	m_loadedMercato = m_dataSet.mercato;
	m_hasData = true;

	m_hasResults = false;
	m_hasPlan = false;
	m_evaluations.clear();
	m_bids.clear();
	m_plan = {};
	m_runCounter++;

	// Un calcul d'effectif en cours porte sur l'ancien jeu de donnees : son resultat (index de joueurs
	// de l'ancien jeu) sera jete a son retour.
	if (IsOptimizing())
		m_optimizationStale = true;
	}

WMPGMercatoEngine::~WMPGMercatoEngine()
	{
	// Sans cela, le destructeur du std::future attendrait la fin du calcul (plusieurs secondes,
	// fenetre deja fermee). L'exception d'annulation est ignoree : plus personne n'attend le resultat.
	if (m_optimizationCancel) m_optimizationCancel->store(true);
	if (m_optimization.valid())
		{
		try { m_optimization.get(); }
		catch (...) {}
		}
	}

void WMPGMercatoEngine::ResetContextOverrides()
	{
	m_dataSet.league = m_loadedLeague;
	m_dataSet.mercato = m_loadedMercato;
	}

// m_owned : deja dans notre effectif. m_available : achetable (ni possede, ni pris par un autre coach).
// m_pendingBids : notre offre en cours par joueur (0 : aucune).
void WMPGMercatoEngine::ComputeAvailability()
	{
	const WMPGMercatoState& mercato = m_dataSet.mercato;
	const std::set<std::string> unavailable(mercato.unavailablePlayerIds.begin(), mercato.unavailablePlayerIds.end());

	std::set<std::string> owned;
	for (const WMPGOwnedPlayer& player : mercato.ownedPlayers)
		owned.insert(player.playerId);

	std::map<std::string, int> pending;
	for (const WMPGPendingBid& bid : mercato.pendingBids)
		pending[bid.playerId] = bid.price;

	m_available.assign(m_dataSet.players.size(), true);
	m_owned.assign(m_dataSet.players.size(), false);
	m_pendingBids.assign(m_dataSet.players.size(), 0);

	for (std::size_t p = 0; p < m_dataSet.players.size(); ++p)
		{
		const std::string& id = m_dataSet.players[p].id;
		m_owned[p] = owned.contains(id);
		m_available[p] = !m_owned[p] && !unavailable.contains(id);
		if (const auto found = pending.find(id); found != pending.end())
			m_pendingBids[p] = found->second;
		}
	}

// Tournoi : prix fixes, pas d'encheres. Les joueurs hors liste MPG (ou exclus par les contraintes) sont indisponibles.
std::vector<WMPGBidRange> WMPGMercatoEngine::TournamentPrices()
	{
	std::vector<WMPGBidRange> bids(m_dataSet.players.size());

	for (std::size_t p = 0; p < m_dataSet.players.size(); ++p)
		{
		const auto price = m_dataSet.tournament->prices.find(m_dataSet.players[p].id);
		WMPGBidRange& bid = bids[p];

		if (price == m_dataSet.tournament->prices.end())
			{
			bid.affordable = false;
			bid.recommended = false;
			bid.comment = "Non eligible pour ce tournoi";
			m_available[p] = false;
			continue;
			}

		bid.minimum = bid.target = bid.maximum = price->second;
		bid.fairValue = bid.marketEstimate = price->second;
		bid.affordable = price->second <= m_dataSet.mercato.remainingBudget;
		bid.comment = "Prix fixe (tournoi)";
		}

	return bids;
	}

void WMPGMercatoEngine::EnforceQuotationFloor(std::vector<WMPGBidRange>& bids) const
	{
	for (std::size_t p = 0; p < bids.size() && p < m_dataSet.players.size(); ++p)
		{
		WMPGBidRange& bid = bids[p];
		const int floor = std::max(1, m_dataSet.players[p].quotation);
		bid.minimum = std::max(bid.minimum, floor);
		bid.target = std::max(bid.target, bid.minimum);
		bid.maximum = std::max(bid.maximum, bid.target);
		}
	}

void WMPGMercatoEngine::EnforceQuotationFloor(WMPGSquadPlan& plan) const
	{
	auto enforce = [&](std::vector<WMPGSquadPick>& picks, std::array<int, WMPG_POSITION_COUNT>& spentByPosition, int& totalCost)
		{
		int raised = 0;
		for (WMPGSquadPick& pick : picks)
			{
			if (pick.owned || pick.playerIndex >= m_dataSet.players.size()) continue;
			const WMPGPlayerProfile& player = m_dataSet.players[pick.playerIndex];
			const int floor = std::max(1, player.quotation);
			if (pick.price >= floor) continue;

			const int delta = floor - pick.price;
			pick.price = floor;
			pick.maximum = std::max(pick.maximum, pick.price);
			spentByPosition[WMPGPositionIndex(player.position)] += delta;
			totalCost += delta;
			raised++;
			}
		return raised;
		};

	const int raised = enforce(plan.picks, plan.spentByPosition, plan.totalCost);
	for (WMPGSquadAlternative& alternative : plan.alternatives)
		enforce(alternative.picks, alternative.spentByPosition, alternative.totalCost);

	// Ne doit jamais arriver (chaque module part de la cote) : signale pour corriger le module fautif.
	if (raised > 0)
		{
		plan.messages.push_back("ANOMALIE : " + std::to_string(raised) + " mise(s) sous la cote relevee(s) a la cote (mise minimale MPG).");
		if (plan.totalCost > plan.budget)
			{
			plan.feasible = false;
			plan.messages.push_back("Budget depasse apres correction : " + std::to_string(plan.totalCost) + " / " + std::to_string(plan.budget) + ", relance le calcul.");
			}
		}
	}

void WMPGMercatoEngine::Run(bool optimize)
	{
	if (!m_hasData)
		return;

	const auto start = std::chrono::steady_clock::now();
	m_lastError.clear();

	try
		{
		// 1. Disponibilite : ni possede, ni achete par un autre coach.
		ComputeAvailability();

		// 2. Evaluation de tous les joueurs, puis 3. fourchettes de mise (prix fixes en tournoi).
		m_evaluations = m_evaluators.Selected().Evaluate(m_dataSet);
		m_bids = m_dataSet.tournament ? TournamentPrices() : m_pricingModels.Selected().Price({ m_dataSet, m_evaluations, m_available });
		EnforceQuotationFloor(m_bids);
		m_hasResults = true;

		// 4. Effectif optimal (synchrone ici ; l'interface passe par RunAsync).
		if (optimize)
			StorePlan(m_optimizers.Selected().Optimize({ m_dataSet, m_evaluations, m_bids, m_available }));
		}
	catch (const std::exception& exception)
		{
		m_lastError = exception.what();
		}

	m_lastRunMilliseconds = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
	m_runCounter++;
	}

void WMPGMercatoEngine::RunOptimizationOnly()
	{
	if (!m_hasResults)
		{
		Run(true);
		return;
		}

	const auto start = std::chrono::steady_clock::now();
	m_lastError.clear();

	try
		{
		StorePlan(m_optimizers.Selected().Optimize({ m_dataSet, m_evaluations, m_bids, m_available }));
		}
	catch (const std::exception& exception)
		{
		m_lastError = exception.what();
		}

	m_lastRunMilliseconds = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
	m_runCounter++;
	}

bool WMPGMercatoEngine::IsOwned(std::size_t playerIndex) const
	{
	return playerIndex < m_owned.size() && m_owned[playerIndex];
	}

bool WMPGMercatoEngine::IsInPlan(std::size_t playerIndex) const
	{
	return m_hasPlan && playerIndex < m_inPlan.size() && m_inPlan[playerIndex];
	}

int WMPGMercatoEngine::GetPendingBid(std::size_t playerIndex) const
	{
	return playerIndex < m_pendingBids.size() ? m_pendingBids[playerIndex] : 0;
	}

bool WMPGMercatoEngine::SaveSettings(const std::filesystem::path& path, const WMPGInterfaceSettings& interfaceSettings) const
	{
	auto& self = const_cast<WMPGMercatoEngine&>(*this);

	WMPGJsonWriter writer;
	writer.BeginObject();
	writer.Key("version").Integer(SETTINGS_VERSION);
	writer.Key("evaluator").String(self.m_evaluators.Selected().GetId());
	writer.Key("pricing").String(self.m_pricingModels.Selected().GetId());
	writer.Key("optimizer").String(self.m_optimizers.Selected().GetId());
	writer.Key("lineup").String(self.m_lineupOptimizers.Selected().GetId());

	writer.Key("modules").BeginObject();
	WriteModules(writer, "evaluator", self.m_evaluators);
	WriteModules(writer, "pricing", self.m_pricingModels);
	WriteModules(writer, "optimizer", self.m_optimizers);
	WriteModules(writer, "lineup", self.m_lineupOptimizers);
	writer.EndObject();

	writer.Key("interface").BeginObject();
	writer.Key("autoRecalculate").Bool(interfaceSettings.autoRecalculate);
	writer.EndObject();

	writer.EndObject();

	std::ofstream stream(path, std::ios::binary | std::ios::trunc);
	if (!stream) return false;

	stream << writer.GetString();
	return static_cast<bool>(stream);
	}

bool WMPGMercatoEngine::LoadSettings(const std::filesystem::path& path, WMPGInterfaceSettings* interfaceSettings)
	{
	std::ifstream stream(path, std::ios::binary);
	if (!stream) return false;

	std::ostringstream content;
	content << stream.rdbuf();

	try
		{
		const Water::WUJson root = Water::WUJson::Parse(content.str());

		// Reglages anterieurs a la version 2 : on garde le nouvel evaluateur par defaut.
		if (root.Get("version").GetInteger(0) >= 2)
			m_evaluators.SelectById(root.Get("evaluator").GetString(""));
		m_pricingModels.SelectById(root.Get("pricing").GetString(""));
		if (root.Get("version").GetInteger(0) >= 3)
			m_optimizers.SelectById(root.Get("optimizer").GetString(""));
		m_lineupOptimizers.SelectById(root.Get("lineup").GetString(""));

		const Water::WUJson modules = root.Get("modules");
		ReadModules(modules, "evaluator", m_evaluators);
		ReadModules(modules, "pricing", m_pricingModels);
		ReadModules(modules, "optimizer", m_optimizers);
		ReadModules(modules, "lineup", m_lineupOptimizers);

		if (interfaceSettings)
			interfaceSettings->autoRecalculate = root.Get("interface").Get("autoRecalculate").GetBool(interfaceSettings->autoRecalculate);

		// Reglages anterieurs a la version 4 : les parametres de prevision recalibres reprennent leur nouvelle valeur par defaut.
		if (root.Get("version").GetInteger(0) < 4)
			{
			static const std::set<std::string> RECALIBRATED =
				{
				"ratingShrinkMatches", "goalPriorD", "goalPriorM", "goalPriorA", "recentRatingWeight", "lowStartFactor", "ratingPerGoal",
				"homeGoalFactor", "awayGoalFactor", "clubShrinkMatches", "concededG", "concededD", "concededM", "concededA", "scoredG", "scoredD", "scoredM", "scoredA",
				};
			for (std::size_t i = 0; i < m_lineupOptimizers.Count(); ++i)
				for (WMPGParameter& parameter : m_lineupOptimizers.At(i).GetParameters().GetParameters())
					if (RECALIBRATED.contains(parameter.id))
						parameter.value = parameter.defaultValue;

			// Evaluateur "points de match attendus" (backtest --modeltest evaluateur).
			static const std::set<std::string> EVALUATOR_RECALIBRATED =
				{
				"club.shrinkMatches", "data.ratingShrinkMatches", "data.goalShrinkMatches", "data.subAppearanceWeight", "data.recentStartWeight",
				"points.conceded.G", "points.conceded.D", "points.conceded.M", "points.conceded.A", "points.ratingPerGoal",
				};
			for (std::size_t i = 0; i < m_evaluators.Count(); ++i)
				if (m_evaluators.At(i).GetId() == "matchpoints")
					for (WMPGParameter& parameter : m_evaluators.At(i).GetParameters().GetParameters())
						if (EVALUATOR_RECALIBRATED.contains(parameter.id))
							parameter.value = parameter.defaultValue;
			}

		// Reglages anterieurs a la version 5 : plafonds d'effectif par poste repris a leur nouvelle valeur par defaut.
		if (root.Get("version").GetInteger(0) < 5)
			{
			static const std::set<std::string> RAISED = { "squad.max.D", "squad.max.M", "squad.max.A" };
			for (std::size_t i = 0; i < m_optimizers.Count(); ++i)
				for (WMPGParameter& parameter : m_optimizers.At(i).GetParameters().GetParameters())
					if (RAISED.contains(parameter.id))
						parameter.value = parameter.defaultValue;
			}
		}
	catch (...)
		{
		return false;
		}

	return true;
	}

// --- Optimisation en arriere-plan --------------------------------------------------

void WMPGMercatoEngine::RunAsync()
	{
	Run(false);
	if (m_hasResults)
		RunOptimizationAsync();
	}

void WMPGMercatoEngine::RunOptimizationAsync()
	{
	if (!m_hasResults)
		return;

	// Un calcul en cours ne s'interrompt pas : on relancera a son retour.
	if (IsOptimizing())
		{
		m_optimizationRestart = true;
		return;
		}

	StartOptimization();
	}

void WMPGMercatoEngine::StartOptimization()
	{
	// Copie des entrees : l'interface peut modifier le contexte pendant le calcul.
	auto inputs = std::make_shared<OptimizationInputs>(OptimizationInputs{ m_dataSet, m_evaluations, m_bids, m_available });
	WMPGSquadOptimizer* optimizer = &m_optimizers.Selected();

	auto cancel = std::make_shared<std::atomic<bool>>(false);

	m_optimizationRestart = false;
	m_optimizationCancel = cancel;
	m_optimization = std::async(std::launch::async, [inputs, optimizer, cancel]()
		{
		return optimizer->Optimize({ inputs->dataSet, inputs->evaluations, inputs->bids, inputs->available, cancel.get() });
		});
	}

bool WMPGMercatoEngine::PollOptimization()
	{
	if (!IsOptimizing() || m_optimization.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
		return false;

	WMPGSquadPlan plan;
	bool failed = false;
	try
		{
		plan = m_optimization.get();
		}
	catch (const std::exception& exception)
		{
		m_lastError = exception.what();
		failed = true;
		}

	// Resultat calcule sur un ancien jeu de donnees : jamais applique.
	const bool stale = m_optimizationStale;
	m_optimizationStale = false;

	// Relance demandee pendant le calcul (y compris si celui-ci a echoue) : seulement si l'evaluation
	// et la cotation courantes existent (l'optimiseur indexe evaluations et mises par joueur).
	if (m_optimizationRestart && m_hasResults)
		{
		StartOptimization();
		return false;
		}
	m_optimizationRestart = false;

	if (failed || stale)
		return false;

	ApplyPlan(std::move(plan));
	return true;
	}

void WMPGMercatoEngine::StorePlan(WMPGSquadPlan plan)
	{
	m_plan = std::move(plan);
	EnforceQuotationFloor(m_plan);
	m_hasPlan = true;

	m_inPlan.assign(m_dataSet.players.size(), false);
	for (const WMPGSquadPick& pick : m_plan.picks)
		if (pick.playerIndex < m_inPlan.size())
			m_inPlan[pick.playerIndex] = true;
	}

void WMPGMercatoEngine::ApplyPlan(WMPGSquadPlan plan)
	{
	StorePlan(std::move(plan));
	m_runCounter++;
	}
