#pragma once

// Fenetres de l'analyse post mortem :
//  - Post mortem : source (competition chargee ou code ligue), equipe analysee, journees jouees ;
//  - Post mortem - Match : detail d'un match passe (compo reelle ou compo optimale rejouee) ;
//  - Post mortem - Compos optimales : meilleure compo de chaque formation, et son score
//    contre tous les coachs de la journee ;
//  - Post mortem - Statistiques : points et moyenne par formation sur toutes les journees.
// Chargement et calculs en arriere-plan ; lecture seule, rien n'est envoye a MPG.

#include "WMPGMercatoData.h"
#include "WMPGPostMortem.h"

#include <WUIPanel.h>

#include <atomic>
#include <functional>
#include <future>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

class WMPGAppState;

// Etat partage par les quatre fenetres post mortem. Deux taches de fond successives :
//  1. chargement (Load) : matchs termines de la competition -> GetData() ;
//  2. analyse (lancee a la fin du chargement, ou quand une option change) : pour chaque
//     journee, compo reelle rejouee et compos optimales (rapide), puis, si l'option est
//     cochee, compo que l'optimiseur de compo aurait recommandee la veille (lent : charge
//     d'abord le detail de tous les joueurs du championnat, garde pour les analyses suivantes).
// Les resultats arrivent journee par journee (Update, a chaque image) : les fenetres
// affichent ce qui est deja calcule. Pendant un nouveau chargement, les donnees
// precedentes restent affichees jusqu'a l'arrivee des nouvelles.
// Lancer un chargement ou une analyse arrete la tache precedente et attend sa fin.
class WMPGPostMortemState
	{
	public:
		// Equipe de l'utilisateur pour un code ligue (dashboard) ; vide si inconnue.
		using TeamResolver = std::function<std::string(const std::string& code)>;

		explicit WMPGPostMortemState(WMPGAppState& app);
		~WMPGPostMortemState();

		WMPGPostMortemState(const WMPGPostMortemState&) = delete;
		WMPGPostMortemState& operator=(const WMPGPostMortemState&) = delete;

		void SetTeamResolver(TeamResolver resolver) { m_resolver = std::move(resolver); }
		std::string ResolveTeam(const std::string& code) const { return m_resolver ? m_resolver(code) : std::string(); }

		void Load(const WMPGPostMortemSource& source);
		void Update();      // A chaque image : recupere les resultats des taches.

		bool IsLoading() const { return m_loadFuture.valid(); }
		void GetLoadProgress(std::string& step, float& progress) const;
		void CancelLoad();
		const std::string& GetError() const { return m_error; }

		const WMPGPostMortemSource& GetSource() const { return m_source; }
		const WMPGPostMortemData* GetData() const { return m_data.get(); }

		const WMPGPostMortemOptions& GetOptions() const { return m_options; }
		void SetOptions(const WMPGPostMortemOptions& options);

		// Analyse de chaque journee de GetData()->gameweeks (nullopt : pas encore calculee ou pas de match).
		const std::vector<std::optional<WMPGPostMortemAnalysis>>& GetAnalyses() const { return m_analyses; }
		bool IsAnalysing() const { return m_analysisFuture.valid(); }
		int GetAnalysedCount() const { return m_analysedCount; }
		std::string GetAnalysisStep() const;
		const std::string& GetRecommendationError() const { return m_recommendationError; }

		// Corrections manuelles modifiees depuis le debut de l'analyse : a relancer.
		bool AreCorrectionsOutdated() const;
		void RestartAnalysis() { StartAnalysis(); }

		WMPGAppState& app;

		int selectedGameweek = -1;      // Index dans GetData()->gameweeks.
		int selectedLineup = -1;        // -1 : compo reelle, -2 : compo de l'optimiseur, sinon index dans optimal.
		bool compareWithAll = false;    // Statistiques : contre tous les coachs (sinon l'adversaire reel).

	private:
		struct LoadJob
			{
			std::atomic<bool> cancel = false;
			mutable std::mutex mutex;
			std::string step;
			float progress = 0.0f;
			};

		// Echange avec le thread d'analyse : done est rempli par le thread et vide par Update.
		struct AnalysisJob
			{
			std::atomic<bool> cancel = false;
			mutable std::mutex mutex;
			std::vector<std::pair<std::size_t, std::optional<WMPGPostMortemAnalysis>>> done;
			std::string step;
			std::string error;
			std::shared_ptr<const WMPGMercatoDataSet> fullData;    // Charge par la tache (a garder).
			};

		void StartAnalysis();
		void StopAnalysis();

		TeamResolver m_resolver;
		WMPGPostMortemSource m_source;
		WMPGPostMortemOptions m_options;
		std::string m_error;

		std::shared_ptr<LoadJob> m_loadJob;
		std::future<WMPGPostMortemData> m_loadFuture;

		std::shared_ptr<const WMPGPostMortemData> m_data;

		std::shared_ptr<AnalysisJob> m_analysisJob;
		std::future<void> m_analysisFuture;
		std::vector<std::optional<WMPGPostMortemAnalysis>> m_analyses;
		int m_analysedCount = 0;
		int m_correctionsStamp = -1;        // app.correctionsGeneration au lancement de l'analyse.
		std::string m_recommendationError;

		// Donnees completes du championnat (optimiseur de compo), gardees d'une analyse a l'autre.
		std::shared_ptr<const WMPGMercatoDataSet> m_fullData;
		int m_fullDataChampionship = 0;
	};

class WMPGPostMortemPanel : public Water::WUIPanel
	{
	public:
		explicit WMPGPostMortemPanel(WMPGPostMortemState& state);

	protected:
		void DrawContent() override;

	private:
		void DrawSource();
		void DrawGameweeks(const WMPGPostMortemData& data);
		void DrawSelectedLineups(const WMPGPostMortemData& data, const WMPGPostMortemAnalysis& analysis);

		WMPGPostMortemState& m_state;
		char m_code[64] = {};               // Code ligue saisi.
	};

class WMPGPostMortemMatchPanel : public Water::WUIPanel
	{
	public:
		explicit WMPGPostMortemMatchPanel(WMPGPostMortemState& state);

	protected:
		void DrawContent() override;

	private:
		WMPGPostMortemState& m_state;
	};

class WMPGPostMortemLineupsPanel : public Water::WUIPanel
	{
	public:
		explicit WMPGPostMortemLineupsPanel(WMPGPostMortemState& state);

	protected:
		void DrawContent() override;

	private:
		WMPGPostMortemState& m_state;
	};

class WMPGPostMortemStatsPanel : public Water::WUIPanel
	{
	public:
		explicit WMPGPostMortemStatsPanel(WMPGPostMortemState& state);

	protected:
		void DrawContent() override;

	private:
		WMPGPostMortemState& m_state;
	};
