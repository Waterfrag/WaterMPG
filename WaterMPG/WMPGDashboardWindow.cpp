#include "WMPGDashboardWindow.h"

#include "WMPGClient.h"

#include <imgui.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <exception>
#include <string>
#include <utility>

namespace
	{
	// Competition chargee (Mes competitions, liste des tournois).
	const ImVec4 ACTIVE_COLOR(0.26f, 0.59f, 0.98f, 1.0f);

	// Championnats proposes pour les simulations (id MPG, nom affiche).
	struct Championship { int id; const char* name; };
	const Championship CHAMPIONSHIPS[] =
		{
			{ 1, "Ligue 1" }, { 2, "Premier League" }, { 3, "Liga" }, { 4, "Ligue 2" }, { 5, "Serie A" }, { 6, "Ligue des champions" }, { 7, "Ligue Super" }
		};

	const char* ChampionshipName(int id)
		{
		for (const Championship& championship : CHAMPIONSHIPS)
			if (championship.id == id)
				return championship.name;
		return "?";
		}

	// Combo de choix du championnat ; index : position dans CHAMPIONSHIPS.
	void ChampionshipCombo(const char* id, int& index)
		{
		ImGui::SetNextItemWidth(ImGui::GetFontSize() * 9.0f);
		if (ImGui::BeginCombo(id, CHAMPIONSHIPS[index].name))
			{
			for (int i = 0; i < IM_ARRAYSIZE(CHAMPIONSHIPS); ++i)
				if (ImGui::Selectable(CHAMPIONSHIPS[i].name, i == index))
					index = i;
			ImGui::EndCombo();
			}
		}

	std::string FormatDelay(long long seconds)
		{
		if (seconds < 0) return "-";
		if (seconds < 3600) return "dans " + std::to_string(seconds / 60) + " min";
		if (seconds < 86400) return "dans " + std::to_string(seconds / 3600) + " h";
		return "dans " + std::to_string(seconds / 86400) + " j " + std::to_string(seconds % 86400 / 3600) + " h";
		}
	}

WMPGDashboardWindow::WMPGDashboardWindow(WMPGClient& client)
	: Water::WUIPanel("DashboardPanel", "Mes competitions", false),
	m_client(client)
	{
	}

WMPGDashboardWindow::~WMPGDashboardWindow()
	{
	m_tournamentsCancel = true;
	if (m_tournamentsRequest.valid()) m_tournamentsRequest.wait();   // Requete non annulable : 10 s au plus.
	}

// Synchrone : bloque l'interface le temps de la requete (connexion, bouton Actualiser).
bool WMPGDashboardWindow::Load()
	{
	m_error.clear();
	m_competitions.clear();

	try
		{
		m_competitions = m_client.GetDashboard();
		}
	catch (const std::exception& exception)
		{
		m_error = exception.what();
		}
	catch (...)
		{
		m_error = "Une erreur inconnue est survenue lors du chargement des compétitions.";
		}

	return m_error.empty();
	}

// Simulation d'un mercato de ligue sans ligue reelle : competition fictive "simulation_<id>",
// sans division ni token requis (donnees publiques) ; le contexte se regle dans Mercato.
void WMPGDashboardWindow::DrawSimulation()
	{
	ImGui::Spacing();
	ImGui::SeparatorText("Simulation sans ligue");
	ImGui::TextDisabled("Donnees publiques uniquement ; contexte a regler dans Mercato.");

	ChampionshipCombo("##SimulationChampionship", m_simulationChampionship);

	ImGui::SameLine();

	if (ImGui::Button("Simuler") && m_competitionSelectedCallback)
		{
		const Championship& championship = CHAMPIONSHIPS[m_simulationChampionship];
		WMPGCompetition competition;
		competition.type = WMPGCompetitionType::League;
		competition.id = "simulation_" + std::to_string(championship.id);
		competition.name = std::string("Simulation ") + championship.name;
		competition.championshipId = championship.id;

		m_competitionSelectedCallback(competition);
		}
	}

// Identifiant MPG d'un tournoi a partir d'une saisie libre : identifiant complet, lien contenant cet identifiant
// ou code court affiche par MPG (UWRRJMHX). Vide si rien d'exploitable.
static std::string TournamentIdFromInput(const std::string& input)
	{
	const std::string prefix = "mpg_tournament_";
	const std::size_t found = input.find(prefix);
	std::string code;
	for (std::size_t i = found == std::string::npos ? 0 : found + prefix.size(); i < input.size(); ++i)
		{
		const unsigned char character = static_cast<unsigned char>(input[i]);
		if (std::isalnum(character)) code += static_cast<char>(std::toupper(character));
		else if (found != std::string::npos) break;       // Fin de l'identifiant dans un lien.
		else if (!std::isspace(character)) return {};
		}
	return code.empty() ? std::string() : prefix + code;
	}

// Liste des tournois publics ouverts, en arriere-plan : MPG met parfois plus de 20 s a repondre.
void WMPGDashboardWindow::StartPublicTournaments()
	{
	if (m_tournamentsRequest.valid()) return;
	m_tournamentError.clear();

	// Copie : l'interface peut changer le token (reconnexion) pendant la requete.
	m_tournamentsRequest = std::async(std::launch::async, [client = m_client, cancel = &m_tournamentsCancel]()
		{
		TournamentsResult result;
		try
			{
			result.tournaments = client.GetPublicTournaments(result.error, cancel);
			result.loaded = true;
			}
		catch (const std::exception& exception)
			{
			result.error = exception.what();
			}
		return result;
		});
	}

// En cas d'echec, la liste deja affichee est gardee.
void WMPGDashboardWindow::PollPublicTournaments()
	{
	if (!m_tournamentsRequest.valid() || m_tournamentsRequest.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;

	TournamentsResult result = m_tournamentsRequest.get();
	m_tournamentError = std::move(result.error);
	if (!result.loaded) return;
	m_tournaments = std::move(result.tournaments);
	m_tournamentsLoaded = true;
	}

void WMPGDashboardWindow::DrawTournaments()
	{
	ImGui::Spacing();
	ImGui::SeparatorText("Tournois : equipe optimale");
	ImGui::TextDisabled("Prix fixes : meilleur effectif pour le budget, contraintes du tournoi comprises.");

	auto open = [&](const WMPGCompetition& tournament)
		{
		if (m_competitionSelectedCallback)
			m_competitionSelectedCallback(tournament);
		};

	// Simulation sur un championnat : reglages d'un tournoi public type, prix = cote.
	// L'id encode les reglages : changer budget ou limite par club donne une autre competition.
	ChampionshipCombo("##TournamentChampionship", m_tournamentChampionship);
	ImGui::SameLine();
	ImGui::SetNextItemWidth(ImGui::GetFontSize() * 5.0f);
	ImGui::InputInt("Budget##TournamentBudget", &m_tournamentBudget, 0);
	m_tournamentBudget = std::clamp(m_tournamentBudget, 18, 2000);
	ImGui::SameLine();
	ImGui::SetNextItemWidth(ImGui::GetFontSize() * 3.0f);
	ImGui::InputInt("Max par club##TournamentClub", &m_tournamentPlayersByClub, 0);
	m_tournamentPlayersByClub = std::clamp(m_tournamentPlayersByClub, 0, 18);
	ImGui::SetItemTooltip("0 : pas de limite");
	ImGui::SameLine();
	if (ImGui::Button("Simuler##Tournament"))
		{
		const Championship& championship = CHAMPIONSHIPS[m_tournamentChampionship];
		WMPGCompetition tournament;
		tournament.type = WMPGCompetitionType::Tournament;
		tournament.id = "simulation_tournament_" + std::to_string(championship.id) + "_" + std::to_string(m_tournamentBudget) + "_" + std::to_string(m_tournamentPlayersByClub);
		tournament.name = std::string("Simulation tournoi ") + championship.name;
		tournament.championshipId = championship.id;
		tournament.simulatedBudget = m_tournamentBudget;
		tournament.simulatedPlayersByClub = m_tournamentPlayersByClub;
		open(tournament);
		}
	ImGui::SetItemTooltip("Tournoi fictif : tous les joueurs du championnat au prix de leur cote, effectif de 18 joueurs.");

	// Tournoi prive ou deja connu : saisie directe de l'identifiant.
	ImGui::SetNextItemWidth(ImGui::GetFontSize() * 16.0f);
	ImGui::InputTextWithHint("##TournamentId", "Code ou lien du tournoi", m_tournamentId, sizeof(m_tournamentId));
	ImGui::SetItemTooltip("Code MPG (ex. UWRRJMHX), identifiant mpg_tournament_... ou lien.\nInutile d'etre inscrit : MPG n'inscrit qu'au premier enregistrement d'une equipe,\nle tournoi n'apparait dans \"Mes ligues et tournois\" qu'ensuite.");
	ImGui::SameLine();
	const std::string typedId = TournamentIdFromInput(m_tournamentId);
	if (ImGui::Button("Calculer##TournamentId") && !typedId.empty())
		{
		WMPGCompetition tournament;
		tournament.type = WMPGCompetitionType::Tournament;
		tournament.id = typedId;
		tournament.name = "Tournoi " + typedId.substr(std::string("mpg_tournament_").size());
		open(tournament);
		}

	PollPublicTournaments();
	const bool loading = m_tournamentsRequest.valid();
	ImGui::BeginDisabled(loading);
	if (ImGui::Button(m_tournamentsLoaded ? "Actualiser les tournois publics" : "Afficher les tournois publics"))
		StartPublicTournaments();
	ImGui::EndDisabled();
	if (loading)
		{
		ImGui::SameLine();
		ImGui::TextDisabled("Lecture en cours...");
		}

	if (!m_tournamentError.empty())
		ImGui::TextWrapped("%s", m_tournamentError.c_str());

	if (!m_tournamentsLoaded)
		return;

	if (m_tournaments.empty())
		{
		ImGui::TextDisabled("Aucun tournoi public ouvert.");
		return;
		}

	constexpr ImGuiTableFlags flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_ScrollY;
	const float height = ImGui::GetTextLineHeightWithSpacing() * (std::min)(10.0f, static_cast<float>(m_tournaments.size()) + 1.5f);

	if (ImGui::BeginTable("##PublicTournaments", 4, flags, ImVec2(0.0f, height)))
		{
		ImGui::TableSetupScrollFreeze(0, 1);
		ImGui::TableSetupColumn("Tournoi", ImGuiTableColumnFlags_WidthStretch, 3.0f);
		ImGui::TableSetupColumn("Championnat", ImGuiTableColumnFlags_WidthStretch, 1.6f);
		ImGui::TableSetupColumn("Coachs", ImGuiTableColumnFlags_WidthStretch, 0.8f);
		ImGui::TableSetupColumn("Debut", ImGuiTableColumnFlags_WidthStretch, 1.2f);
		ImGui::TableHeadersRow();

		for (const WMPGCompetition& tournament : m_tournaments)
			{
			ImGui::PushID(tournament.id.c_str());
			ImGui::TableNextRow();
			ImGui::TableSetColumnIndex(0);
			if (tournament.id == m_selectedCompetitionId)
				ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0, ImGui::GetColorU32(ImVec4(ACTIVE_COLOR.x, ACTIVE_COLOR.y, ACTIVE_COLOR.z, 0.35f)));
			if (ImGui::Selectable(tournament.name.c_str(), tournament.id == m_selectedCompetitionId, ImGuiSelectableFlags_SpanAllColumns))
				open(tournament);
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("Calculer l'equipe optimale pour ce tournoi\n%s", tournament.id.c_str());
			ImGui::TableSetColumnIndex(1); ImGui::TextUnformatted(ChampionshipName(tournament.championshipId));
			ImGui::TableSetColumnIndex(2); ImGui::Text("%d", tournament.usersQuantity);
			ImGui::TableSetColumnIndex(3); ImGui::TextUnformatted(FormatDelay(tournament.startInSeconds).c_str());
			ImGui::PopID();
			}

		ImGui::EndTable();
		}
	}

void WMPGDashboardWindow::DrawContent()
	{
	DrawSimulation();
	DrawTournaments();
	ImGui::Spacing();
	ImGui::SeparatorText("Mes ligues et tournois");

	if (!m_error.empty())
		{
		ImGui::TextWrapped("%s", m_error.c_str());
		ImGui::Spacing();

		if (ImGui::Button("Reessayer"))
			Load();

		return;
		}

	if (m_competitions.empty())
		{
		ImGui::TextUnformatted("Aucune competition.");
		ImGui::Spacing();

		if (ImGui::Button("Actualiser"))
			Load();

		return;
		}

	if (ImGui::SmallButton("Actualiser"))
		Load();

	ImGui::Separator();
	ImGui::Spacing();

	for (const WMPGCompetition& competition : m_competitions)
		DrawCompetitionWidget(competition);
	}

void WMPGDashboardWindow::DrawCompetitionWidget(const WMPGCompetition& competition)
	{
	constexpr float WIDGET_HEIGHT = 72.0f;
	constexpr float WIDGET_PADDING = 12.0f;
	constexpr float WIDGET_ROUNDING = 5.0f;

	const bool isLeague = competition.type == WMPGCompetitionType::League;
	const char* typeLabel = isLeague ? "Ligue" : "Tournoi";

	ImGui::PushID(static_cast<int>(competition.type));
	ImGui::PushID(competition.id.c_str());

	const ImVec2 cursorPosition = ImGui::GetCursorScreenPos();
	const float width = ImGui::GetContentRegionAvail().x;

	ImGui::InvisibleButton("##Competition", ImVec2(width, WIDGET_HEIGHT));

	const bool hovered = ImGui::IsItemHovered();
	const bool clicked = ImGui::IsItemClicked();

	ImDrawList* drawList = ImGui::GetWindowDrawList();

	const ImVec2 min = ImGui::GetItemRectMin();
	const ImVec2 max = ImGui::GetItemRectMax();

	// Competition chargee : fond teinte de la couleur d'accent, bordure epaisse, barre a gauche et badge "Active".
	const bool selected = competition.id == m_selectedCompetitionId;
	const ImU32 backgroundColor = selected ? ImGui::GetColorU32(ImVec4(ACTIVE_COLOR.x, ACTIVE_COLOR.y, ACTIVE_COLOR.z, hovered ? 0.45f : 0.32f))
		: ImGui::GetColorU32(hovered ? ImGuiCol_HeaderHovered : ImGuiCol_FrameBg);
	const ImU32 borderColor = selected ? ImGui::GetColorU32(ACTIVE_COLOR) : ImGui::GetColorU32(ImGuiCol_Border);
	const ImU32 textColor = ImGui::GetColorU32(ImGuiCol_Text);
	const ImU32 secondaryTextColor = ImGui::GetColorU32(ImGuiCol_TextDisabled);

	drawList->AddRectFilled(min, max, backgroundColor, WIDGET_ROUNDING);
	drawList->AddRect(min, max, borderColor, WIDGET_ROUNDING, 0, selected ? 2.5f : 1.0f);
	if (selected)
		{
		drawList->AddRectFilled(min, ImVec2(min.x + 6.0f, max.y), ImGui::GetColorU32(ACTIVE_COLOR), WIDGET_ROUNDING, ImDrawFlags_RoundCornersLeft);
		const char* badge = "Active";
		const ImVec2 badgeSize = ImGui::CalcTextSize(badge);
		const ImVec2 badgeMin(max.x - WIDGET_PADDING - badgeSize.x - 12.0f, min.y + 10.0f);
		const ImVec2 badgeMax(max.x - WIDGET_PADDING, badgeMin.y + badgeSize.y + 6.0f);
		drawList->AddRectFilled(badgeMin, badgeMax, ImGui::GetColorU32(ACTIVE_COLOR), 4.0f);
		drawList->AddText(ImVec2(badgeMin.x + 6.0f, badgeMin.y + 3.0f), IM_COL32(255, 255, 255, 255), badge);
		}

	const ImVec2 namePosition(cursorPosition.x + WIDGET_PADDING, cursorPosition.y + 10.0f);
	const ImVec2 typePosition(cursorPosition.x + WIDGET_PADDING, cursorPosition.y + 40.0f);

	drawList->AddText(namePosition, textColor, competition.name.c_str());
	drawList->AddText(typePosition, secondaryTextColor, typeLabel);

	if (hovered)
		ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);

	if (clicked && m_competitionSelectedCallback)
		m_competitionSelectedCallback(competition);

	ImGui::Spacing();

	ImGui::PopID();
	ImGui::PopID();
	}