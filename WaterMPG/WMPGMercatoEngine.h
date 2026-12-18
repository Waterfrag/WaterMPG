#pragma once

// Orchestration du pipeline d'aide au mercato :
//
//   WMPGMercatoDataSet -> evaluateur -> cotation -> optimiseur -> resultats
//
// Chaque etape est un module interchangeable choisi parmi ceux enregistres dans
// le constructeur (WMPGMercatoEngine.cpp). Pour essayer une nouvelle fonction
// d'evaluation, de cotation ou d'optimisation : creer la classe, l'enregistrer,
// la selectionner dans l'UI. Les parametres de tous les modules sont sauvegardes
// dans un fichier JSON.

#include "WMPGEvaluation.h"
#include "WMPGMercatoData.h"
#include "WMPGPricing.h"
#include "WMPGLineupOptimizer.h"
#include "WMPGSquadOptimizer.h"

#include <atomic>
#include <filesystem>
#include <future>
#include <memory>
#include <string>
#include <vector>

// Liste des modules disponibles pour une etape et module selectionne (jamais vide : le
// constructeur du moteur en enregistre au moins un par etape).
template <typename Module>
class WMPGModuleList
	{
	public:
		void Add(std::unique_ptr<Module> module) { m_modules.push_back(std::move(module)); }

		std::size_t Count() const { return m_modules.size(); }
		Module& At(std::size_t index) { return *m_modules[index]; }

		Module& Selected() { return *m_modules[m_selected]; }
		std::size_t GetSelectedIndex() const { return m_selected; }
		void Select(std::size_t index) { if (index < m_modules.size()) m_selected = index; }

		bool SelectById(const std::string& id)
			{
			for (std::size_t i = 0; i < m_modules.size(); ++i)
				if (m_modules[i]->GetId() == id) { m_selected = i; return true; }
			return false;
			}

	private:
		std::vector<std::unique_ptr<Module>> m_modules;
		std::size_t m_selected = 0;
	};

// Options de l'interface enregistrees avec les reglages (section "interface" de settings.json).
struct WMPGInterfaceSettings
	{
	bool autoRecalculate = false;   // Recalcul a chaque modification de reglage.
	};

class WMPGMercatoEngine
	{
	public:
		WMPGMercatoEngine();
		~WMPGMercatoEngine();           // Annule l'optimisation en cours et attend sa fin.

		WMPGMercatoEngine(const WMPGMercatoEngine&) = delete;
		WMPGMercatoEngine& operator=(const WMPGMercatoEngine&) = delete;

		// --- Modules ---
		WMPGModuleList<WMPGPlayerEvaluator>& GetEvaluators() { return m_evaluators; }
		WMPGModuleList<WMPGPricingModel>& GetPricingModels() { return m_pricingModels; }
		WMPGModuleList<WMPGSquadOptimizer>& GetOptimizers() { return m_optimizers; }
		WMPGModuleList<WMPGLineupOptimizer>& GetLineupOptimizers() { return m_lineupOptimizers; }

		// --- Donnees ---
		void SetDataSet(WMPGMercatoDataSet dataSet);
		bool HasData() const { return m_hasData; }
		WMPGMercatoDataSet& GetDataSet() { return m_dataSet; }
		const WMPGMercatoDataSet& GetDataSet() const { return m_dataSet; }

		// Restaure le contexte (ligue / mercato) tel que charge, apres modifications manuelles.
		void ResetContextOverrides();

		// --- Calcul ---
		// Evaluation + cotation (+ optimisation si optimize).
		void Run(bool optimize);
		void RunOptimizationOnly();

		// Interface : evaluation + cotation tout de suite, effectif en arriere-plan (l'optimiseur peut
		// simuler des matchs pendant plusieurs secondes). PollOptimization a chaque image.
		void RunAsync();
		void RunOptimizationAsync();
		bool PollOptimization();
		bool IsOptimizing() const { return m_optimization.valid(); }

		bool HasResults() const { return m_hasResults; }
		bool HasPlan() const { return m_hasPlan; }

		const std::vector<WMPGPlayerEvaluation>& GetEvaluations() const { return m_evaluations; }
		const std::vector<WMPGBidRange>& GetBids() const { return m_bids; }
		const std::vector<bool>& GetAvailability() const { return m_available; }
		const WMPGSquadPlan& GetPlan() const { return m_plan; }

		bool IsOwned(std::size_t playerIndex) const;
		bool IsInPlan(std::size_t playerIndex) const;
		// Notre offre en cours sur ce joueur (0 : aucune).
		int GetPendingBid(std::size_t playerIndex) const;

		// Incremente a chaque calcul : permet a l'UI de savoir quand rafraichir.
		std::size_t GetRunCounter() const { return m_runCounter; }

		const std::string& GetLastError() const { return m_lastError; }
		double GetLastRunMilliseconds() const { return m_lastRunMilliseconds; }

		// --- Configuration ---
		bool SaveSettings(const std::filesystem::path& path, const WMPGInterfaceSettings& interfaceSettings = {}) const;
		// interfaceSettings : options de l'interface lues si presentes (sinon inchangees).
		bool LoadSettings(const std::filesystem::path& path, WMPGInterfaceSettings* interfaceSettings = nullptr);

	private:
		void ComputeAvailability();
		void StartOptimization();
		// Retient le plan (cote plancher appliquee) et marque ses joueurs. ApplyPlan signale en plus le
		// changement a l'interface (calcul en arriere-plan termine).
		void StorePlan(WMPGSquadPlan plan);
		void ApplyPlan(WMPGSquadPlan plan);
		std::vector<WMPGBidRange> TournamentPrices();
		// La cote est la mise minimale MPG : aucune fourchette ni mise prevue ne descend dessous,
		// quel que soit le module de prix ou l'optimiseur.
		void EnforceQuotationFloor(std::vector<WMPGBidRange>& bids) const;
		void EnforceQuotationFloor(WMPGSquadPlan& plan) const;

		WMPGModuleList<WMPGPlayerEvaluator> m_evaluators;
		WMPGModuleList<WMPGPricingModel> m_pricingModels;
		WMPGModuleList<WMPGSquadOptimizer> m_optimizers;
		WMPGModuleList<WMPGLineupOptimizer> m_lineupOptimizers;

		WMPGMercatoDataSet m_dataSet;
		WMPGLeagueContext m_loadedLeague;
		WMPGMercatoState m_loadedMercato;
		bool m_hasData = false;

		std::vector<WMPGPlayerEvaluation> m_evaluations;
		std::vector<WMPGBidRange> m_bids;
		std::vector<bool> m_available;
		std::vector<bool> m_owned;
		std::vector<int> m_pendingBids;
		std::vector<bool> m_inPlan;

		struct OptimizationInputs
			{
			WMPGMercatoDataSet dataSet;
			std::vector<WMPGPlayerEvaluation> evaluations;
			std::vector<WMPGBidRange> bids;
			std::vector<bool> available;
			};
		std::future<WMPGSquadPlan> m_optimization;
		std::shared_ptr<std::atomic<bool>> m_optimizationCancel;   // Partage avec le calcul en cours.
		bool m_optimizationRestart = false;     // Donnees ou reglages changes pendant le calcul : resultat perime, relancer.
		bool m_optimizationStale = false;       // Jeu de donnees remplace pendant le calcul : resultat a jeter.
		WMPGSquadPlan m_plan;

		bool m_hasResults = false;
		bool m_hasPlan = false;

		std::string m_lastError;
		double m_lastRunMilliseconds = 0.0;
		std::size_t m_runCounter = 0;
	};
