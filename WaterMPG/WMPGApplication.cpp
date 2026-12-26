#include "WMPGApplication.h"

#include "WMPGCache.h"
#include "resource.h"

#include <imgui.h>
#include <chrono>
#include <sstream>
#include <algorithm>
#include <cmath>

WMPGApplication::WMPGApplication():
	m_layout("Main"),
	m_dashboardPanel(m_state.client),
	m_mercatoPanel(m_state),
	m_preparationPanel(m_state),
	m_livePanel(m_state),
	m_leagueAnalysisPanel(m_state),
	m_championshipPanel(m_state),
	m_playerPanel(m_state),
	m_squadPanel(m_state),
	m_settingsPanel(m_state),
	m_postMortem(m_state),
	m_postMortemPanel(m_postMortem),
	m_postMortemMatchPanel(m_postMortem),
	m_postMortemLineupsPanel(m_postMortem),
	m_postMortemStatsPanel(m_postMortem),
	m_showTokenWindow(true)
	{
	// Fermees jusqu'au chargement d'une ligue ou d'un tournoi.
	m_postMortemPanel.Close();
	m_postMortemMatchPanel.Close();
	m_postMortemLineupsPanel.Close();
	m_postMortemStatsPanel.Close();

	// Code ligue saisi dans le post mortem : notre equipe d'apres le dashboard. Le code
	// peut etre l'id de ligue (mpg_league_XXX), une division (mpg_division_XXX_...) ou XXX seul.
	m_postMortem.SetTeamResolver([this](const std::string& code)
		{
		std::string key = code;
		if (key.rfind("mpg_league_", 0) == 0) key = key.substr(11);
		for (const WMPGCompetition& competition : m_dashboardPanel.GetCompetitions())
			if (competition.id == code || competition.divisionId == code || competition.id == "mpg_league_" + key
				|| competition.divisionId.rfind("mpg_division_" + key + "_", 0) == 0)
				return competition.teamId;
		return std::string();
		});
	// Un seul chargement a la fois : StartLoad ignore un clic pendant un chargement, la
	// competition surlignee dans le dashboard ne doit donc pas changer non plus.
	m_dashboardPanel.SetCompetitionSelectedCallback([this](const WMPGCompetition& competition)
		{
		if (m_state.IsLoading())
			return;
		m_dashboardPanel.SetSelectedCompetitionId(competition.id);
		m_state.StartLoad(competition);
		});
	}

bool WMPGApplication::Create()
	{
	// Fenetre rouverte sur le meme ecran, maximisee si elle l'etait a la fermeture.
	SetWindowPlacementFile((WMPGGetDataDirectory() / "window.ini").wstring());

	if (!WUIApplication::Create(L"WaterMPG", 1280, 720, Water::WUIWindowState::Normal, IDI_WATERMPG))
		return false;

	return true;
	}

int WMPGApplication::Run()
	{
	return WUIApplication::Run(
		[this]()
		{
		Draw();
		},
		[this]()
		{
		DrawMenu();
		});
	}

// Disposition initiale des panneaux (WUIDockLayout la retrouve avec "Reinitialiser la disposition").
void WMPGApplication::SetupLayout()
	{
	auto root = m_layout.Root();

	auto [left, rest] = root.SplitLeft(0.24f);
	auto [leftTop, leftBottom] = left.SplitTop(0.30f);
	auto [right, center] = rest.SplitRight(0.34f);
	auto [rightTop, rightBottom] = right.SplitTop(0.50f);

	leftTop.Dock(m_dashboardPanel);
	leftBottom.Dock(m_settingsPanel);
	center.Dock(m_mercatoPanel);
	center.Dock(m_preparationPanel);
	center.Dock(m_livePanel);
	center.Dock(m_leagueAnalysisPanel);
	center.Dock(m_championshipPanel);
	center.Dock(m_postMortemPanel);
	center.Dock(m_postMortemMatchPanel);
	center.Dock(m_postMortemLineupsPanel);
	center.Dock(m_postMortemStatsPanel);
	rightTop.Dock(m_playerPanel);
	rightBottom.Dock(m_squadPanel);
	}

// Le chargement (synchrone) du dashboard sert de test du token : il n'est memorise qu'en cas de succes.
std::string WMPGApplication::Connect(const std::string& token)
	{
	m_state.client.SetToken(token);

	if (!m_state.client.IsAuthenticated())
		return "Token vide.";

	if (!m_dashboardPanel.Load())
		{
		m_state.client.SetToken("");
		return m_dashboardPanel.GetError();
		}

	m_state.SaveToken(m_state.client.GetToken());
	m_showTokenWindow = false;
	SetupLayout();
	return {};
	}

void WMPGApplication::Draw()
	{
	// Au premier affichage : tente la connexion avec le token memorise, et ne
	// demande un token que s'il n'y en a pas ou si la connexion echoue.
	if (!m_savedTokenTried)
		{
		m_savedTokenTried = true;
		m_cleanJob = std::async(std::launch::async, []() { return WMPGBank::Clean(true); });

		const std::string savedToken = m_state.LoadSavedToken();
		if (!savedToken.empty())
			{
			const std::string error = Connect(savedToken);
			if (!error.empty())
				m_tokenWindow.SetError("Le token enregistre n'a pas permis de se connecter : " + error);
			}
		}

	if (m_showTokenWindow)
		{
		if (m_tokenWindow.Draw())
			{
			const std::string error = Connect(m_tokenWindow.GetToken());
			if (!error.empty())
				m_tokenWindow.SetError("Connexion impossible : " + error);
			}
		return;
		}

	// Resultats des taches de fond (chargement, effectif optimal, post mortem) recuperes avant
	// tout dessin : les panneaux voient le meme etat pendant toute l'image.
	m_state.Update();
	m_postMortem.Update();

	m_layout.Draw();

	m_dashboardPanel.Draw();
	m_mercatoPanel.Draw();
	m_preparationPanel.Draw();
	m_livePanel.Draw();
	m_leagueAnalysisPanel.Draw();
	m_championshipPanel.Draw();
	m_playerPanel.Draw();
	m_squadPanel.Draw();
	m_settingsPanel.Draw();
	DrawBank();
	m_postMortemPanel.Draw();
	m_postMortemMatchPanel.Draw();
	m_postMortemLineupsPanel.Draw();
	m_postMortemStatsPanel.Draw();

	// Nouvelles donnees : onglet de l'etape en cours, et post mortem de la competition. Les
	// panneaux relancent eux-memes leurs calculs en voyant changer la generation.
	if (m_focusedGeneration != m_state.dataGeneration)
		{
		m_focusedGeneration = m_state.dataGeneration;
		FocusPhasePanel(m_state.GetPhase());
		StartPostMortem();
		}

	// "###id" a le meme hash que "titre###id" : le titre affiche n'importe pas.
	if (!m_pendingFocus.empty())
		{
		ImGui::SetWindowFocus(m_pendingFocus.c_str());
		m_pendingFocus.clear();
		}
	}

void WMPGApplication::FocusPhasePanel(WMPGLeaguePhase phase)
	{
	switch (phase)
		{
		case WMPGLeaguePhase::Preparation: m_pendingFocus = "###" + m_preparationPanel.GetId(); break;
		case WMPGLeaguePhase::Live:
		case WMPGLeaguePhase::Finished: m_pendingFocus = "###" + m_livePanel.GetId(); break;
		default: m_pendingFocus = "###" + m_mercatoPanel.GetId(); break;
		}
	}

// Les simulations (pas de code MPG) sont exclues : le post mortem rejoue les matchs reels.
void WMPGApplication::StartPostMortem()
	{
	if (!m_state.competition || m_state.competition->IsSimulatedTournament() || !m_state.client.IsAuthenticated())
		return;

	const WMPGCompetition& competition = *m_state.competition;
	WMPGPostMortemSource source;
	source.code = competition.type == WMPGCompetitionType::Tournament ? competition.id : competition.divisionId;
	source.myTeamId = competition.teamId;
	if (source.code.empty())
		return;

	OpenPostMortemPanels();

	// Meme competition deja chargee (rechargement des donnees) : on garde l'analyse en cours.
	const WMPGPostMortemSource& current = m_postMortem.GetSource();
	if (current.code == source.code && current.myTeamId == source.myTeamId && (m_postMortem.GetData() || m_postMortem.IsLoading()))
		return;

	m_postMortem.Load(source);
	}

void WMPGApplication::OpenPostMortemPanels()
	{
	m_postMortemPanel.Open();
	m_postMortemMatchPanel.Open();
	m_postMortemLineupsPanel.Open();
	m_postMortemStatsPanel.Open();
	}

void WMPGApplication::DrawMenu()
	{
	if (m_showTokenWindow) return;
	if (ImGui::BeginMenu("Fichier"))
		{
		if(ImGui::MenuItem("Banque de scénarios",nullptr,&m_showBank)) m_diskBytes=WMPGBank::DiskBytes();
		ImGui::EndMenu();
		}

	if (ImGui::BeginMenu("Paramètres"))
		{
		if (ImGui::MenuItem("Recalcul automatique", nullptr, &m_state.autoRecalculate))
			m_state.SaveSettings();

		if (ImGui::MenuItem("Recalculer", nullptr, false, m_state.engine.HasData()))
			m_state.Recalculate();

		if (ImGui::MenuItem("Recharger les paramètres"))
			{
			m_state.LoadSettings();
			m_state.Recalculate();
			}

		ImGui::EndMenu();
		}

	if (ImGui::BeginMenu("Affichage"))
		{
		if (ImGui::MenuItem("Mercato")) m_pendingFocus = "###" + m_mercatoPanel.GetId();
		if (ImGui::MenuItem("Preparation du match")) m_pendingFocus = "###" + m_preparationPanel.GetId();
		if (ImGui::MenuItem("Match en direct")) m_pendingFocus = "###" + m_livePanel.GetId();
		if (ImGui::MenuItem("Analyse de ligue")) { m_leagueAnalysisPanel.Open(); m_pendingFocus = "###" + m_leagueAnalysisPanel.GetId(); }
		if (ImGui::MenuItem("Championnats")) { m_championshipPanel.Open(); m_pendingFocus = "###" + m_championshipPanel.GetId(); }
		if (ImGui::MenuItem("Etape en cours de la ligue", nullptr, false, m_state.engine.HasData())) FocusPhasePanel(m_state.GetPhase());
		ImGui::Separator();
		if (ImGui::MenuItem("Post mortem"))
			{
			OpenPostMortemPanels();
			m_pendingFocus = "###" + m_postMortemPanel.GetId();
			}
		if (ImGui::MenuItem("Post mortem - Match")) { m_postMortemMatchPanel.Open(); m_pendingFocus = "###" + m_postMortemMatchPanel.GetId(); }
		if (ImGui::MenuItem("Post mortem - Compos optimales")) { m_postMortemLineupsPanel.Open(); m_pendingFocus = "###" + m_postMortemLineupsPanel.GetId(); }
		if (ImGui::MenuItem("Post mortem - Statistiques")) { m_postMortemStatsPanel.Open(); m_pendingFocus = "###" + m_postMortemStatsPanel.GetId(); }
		ImGui::Separator();

		if (ImGui::MenuItem("Réinitialiser la disposition"))
			m_layout.Reset();

		ImGui::EndMenu();
		}
	}
void WMPGApplication::DrawBank()
	{
	if(!m_showBank) return;
	using namespace WMPGBank;
	if(m_bankJob.valid() && m_bankJob.wait_for(std::chrono::seconds(0))==std::future_status::ready)
		{
		try
			{
			auto report=m_bankJob.get();
			m_bankReport=(report.ok?"OK\n":"Incomplet ou interrompu\n")+report.text;
			}
		catch(const std::exception& e) { m_bankReport=e.what(); }
		m_diskBytes=DiskBytes();
		}
	ImGui::SetNextWindowSize(ImVec2(850,570),ImGuiCond_FirstUseEver);
	if(ImGui::Begin("Banque de scénarios",&m_showBank))
		{
		if(m_cleanJob.valid() && m_cleanJob.wait_for(std::chrono::seconds(0))==std::future_status::ready)
			{
			m_cleanReport=m_cleanJob.get();
			m_diskBytes=DiskBytes();
			}
		const auto stats=Stats();
		ImGui::Text("RAM %.1f / %d Mio   SQLite %.1f Mio",stats.bytes/1048576.0,MemoryMiB,m_diskBytes/1048576.0);
		ImGui::Text("Blocs en session : RAM %llu   disque %llu   générés %llu   corrompus %llu   erreurs %llu",
			static_cast<unsigned long long>(stats.hits),static_cast<unsigned long long>(stats.reads),
			static_cast<unsigned long long>(stats.generated),static_cast<unsigned long long>(stats.corrupt),
			static_cast<unsigned long long>(stats.errors));
		ImGui::Text("Temps cumulés (ms) : génération %.1f   lecture %.1f   écriture %.1f   projection %.1f",
			stats.generationUs/1000.,stats.readUs/1000.,stats.writeUs/1000.,stats.projectionUs/1000.);
		ImGui::TextDisabled("Les calculs n'utilisent que la RAM. Base nettoyée au démarrage : plus de %d jours, ou %d Mio dépassés.",MaxAgeDays,MaxDiskMiB);
		if(!m_cleanReport.empty()) ImGui::TextWrapped("%s",m_cleanReport.c_str());
		if(ImGui::Button("Actualiser la taille")) m_diskBytes=DiskBytes();
		ImGui::SameLine();
		if(ImGui::Button("Libérer la RAM")) ReleaseMemory();
		auto& engine=m_state.engine;
		if(m_bankJob.valid())
			{
			ImGui::TextUnformatted("Calcul sur les données du lancement...");
			if(ImGui::Button("Annuler")) m_stopBank=true;
			}
		else if(engine.HasData())
			{
			const auto& data=engine.GetDataSet();
			if(m_bankGeneration!=m_state.dataGeneration)
				{
				m_bankGeneration=m_state.dataGeneration;
				m_request.first=m_request.last=WMPGCorrectionGameweek(data);
				m_bankReport.clear();
				}
			ImGui::Text("Championnat %s   Saison %d",data.league.championshipId.c_str(),data.league.season);
			ImGui::InputInt("Première journée",&m_request.first);
			ImGui::InputInt("Dernière journée",&m_request.last);
			ImGui::InputInt("Scénarios par lot",&m_request.count,1000,10000);
			ImGui::SliderInt("Threads",&m_request.workers,1,16);
			if(!m_request.allLots) ImGui::Checkbox("Ajouter le lot de validation du mercato",&m_request.marketLots);
			ImGui::Checkbox("Inclure validation, robustesse, finalistes, audit et titre",&m_request.allLots);
			const auto& parameters=engine.GetLineupOptimizers().Selected().GetParameters();
			const double blocks=std::ceil((std::max)(0.0,double(m_request.count))/1024.);
			const double lots=m_request.allLots ? (parameters.Get("stress")>0 && (parameters.Get("robustness")!=0 || parameters.Get("decision")==1) ? 11 : 5) : (m_request.marketLots ? 2 : 1);
			const double weeks=(std::max)(0.0,double(m_request.last)-m_request.first+1);
			ImGui::Text("Volume indicatif hors en-têtes et scores : %.1f Mio",weeks*lots*blocks*data.players.size()*8/1024.);
			if(stats.errors) ImGui::TextWrapped("Erreur SQLite, cache RAM disponible : %s",LastError().c_str());
			auto launch=[&](Action action)
				{
				m_request.action=action;
				m_stopBank=false;
				m_bankReport.clear();
				auto params=engine.GetLineupOptimizers().Selected().GetParameters();
				m_bankJob=std::async(std::launch::async,[this,snapshot=data,params,request=m_request]()
					{ return WMPGBank::Prepare(snapshot,params,request,&m_stopBank); });
				};
			if(ImGui::Button("Générer / compléter")) launch(Action::Generate);
			ImGui::SameLine();
			if(ImGui::Button("Vérifier sur disque")) launch(Action::Validate);
			ImGui::SameLine();
			if(ImGui::Button("Chronométrer deux passages")) launch(Action::Benchmark);
			}
		else ImGui::TextUnformatted("Charger une compétition pour préparer ses scénarios.");
		if(!m_bankReport.empty())
			{
			ImGui::InputText("Filtrer le rapport",m_searchBank,sizeof m_searchBank);
			if(ImGui::Button("Copier le rapport")) ImGui::SetClipboardText(m_bankReport.c_str());
			ImGui::BeginChild("ScenarioReport",ImVec2(0,0),ImGuiChildFlags_None,ImGuiWindowFlags_HorizontalScrollbar);
			if(!m_searchBank[0]) ImGui::TextUnformatted(m_bankReport.c_str());
			else
				{
				std::istringstream lines(m_bankReport);
				std::string line;
				while(std::getline(lines,line)) if(line.find(m_searchBank)!=std::string::npos) ImGui::TextUnformatted(line.c_str());
				}
			ImGui::EndChild();
			}
		}
	ImGui::End();
	}
