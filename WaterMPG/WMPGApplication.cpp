#include "WMPGApplication.h"

#include "WMPGCache.h"
#include "resource.h"

#include <imgui.h>

WMPGApplication::WMPGApplication():
	m_layout("Main"),
	m_dashboardPanel(m_state.client),
	m_mercatoPanel(m_state),
	m_preparationPanel(m_state),
	m_livePanel(m_state),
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
	m_playerPanel.Draw();
	m_squadPanel.Draw();
	m_settingsPanel.Draw();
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
		// Menu vide pour l'instant (les donnees sont chargees depuis "Mes competitions").
		ImGui::EndMenu();
		}

	if (ImGui::BeginMenu("Paramètres"))
		{
		ImGui::MenuItem("Recalcul automatique", nullptr, &m_state.autoRecalculate);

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