#include "WMPGLivePanel.h"

#include "WMPGAppState.h"

#include <WUJson.h>

#include <imgui.h>

#include <ctime>

namespace
	{
	const ImVec4 COLOR_GOOD(0.4f, 0.9f, 0.4f, 1.0f);
	const ImVec4 COLOR_WARNING(1.0f, 0.6f, 0.3f, 1.0f);
	const ImVec4 COLOR_BAD(1.0f, 0.4f, 0.4f, 1.0f);
	const ImVec4 COLOR_PENDING(0.6f, 0.6f, 0.7f, 1.0f);

	std::string Now()
		{
		const std::time_t now = std::time(nullptr);
		std::tm local {};
		localtime_s(&local, &now);
		char buffer[16];
		std::strftime(buffer, sizeof(buffer), "%H:%M:%S", &local);
		return buffer;
		}

	const char* OriginName(WMPGLineupOrigin origin)
		{
		switch (origin)
			{
			case WMPGLineupOrigin::TacticalSub: return "Rempl. tactique";
			case WMPGLineupOrigin::LiveSub: return "Rempl. live";
			case WMPGLineupOrigin::Replacement: return "Remplacant";
			case WMPGLineupOrigin::Rotaldo: return "Rotaldo";
			default: return "";
			}
		}

	ImVec4 RatingColor(double rating)
		{
		if (rating >= 7.0) return COLOR_GOOD;
		if (rating >= 5.0) return ImGui::GetStyleColorVec4(ImGuiCol_Text);
		if (rating >= 4.0) return COLOR_WARNING;
		return COLOR_BAD;
		}
	}

WMPGLivePanel::WMPGLivePanel(WMPGAppState& state)
	: Water::WUIPanel("LivePanel", "Match en direct", false),
	m_state(state)
	{
	}

WMPGLivePanel::~WMPGLivePanel()
	{
	if (m_future.valid()) m_future.wait();
	}

void WMPGLivePanel::SetMatch(WMPGDivisionMatch match)
	{
	m_match = std::move(match);

	// Match valide : compo finale renvoyee par MPG (remplacements deja faits).
	m_engineMatch = m_match->status == WMPGDivisionMatchStatus::Finished ? WMPGFinalLineupMatch(*m_match) : m_match->match;
	m_result = m_engine.Play(m_engineMatch, true);
	}

void WMPGLivePanel::StartRefresh()
	{
	if (!m_match || m_future.valid()) return;

	const WMPGClient& client = m_state.client;
	const std::string id = m_match->id;
	const WMPGTieBreak tieBreak = m_match->match.tieBreak;
	const int gameweek = m_match->divisionGameweek;

	m_lastRefresh = std::chrono::steady_clock::now();
	m_future = std::async(std::launch::async, [&client, id, tieBreak, gameweek]()
		{
		Fetched fetched;
		try
			{
			WMPGDivisionMatch match = WMPGParseDivisionMatch(Water::WUJson::Parse(client.GetAuthenticated((id.rfind("mpg_tournament_match", 0) == 0 ? "/tournament-match/" : "/division-match/") + id)));
			match.match.tieBreak = tieBreak;
			if (match.divisionGameweek == 0) match.divisionGameweek = gameweek;
			fetched.match = std::move(match);
			}
		catch (const std::exception& exception)
			{
			fetched.error = exception.what();
			}
		return fetched;
		});
	}

void WMPGLivePanel::PollRefresh()
	{
	if (!m_future.valid() || m_future.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
		return;

	Fetched fetched = m_future.get();
	if (fetched.match)
		{
		SetMatch(std::move(*fetched.match));
		m_lastUpdate = Now();
		m_error.clear();
		}
	else
		m_error = fetched.error;
	}

std::string WMPGLivePanel::Name(int player) const
	{
	if (player < 0 || player >= static_cast<int>(m_engineMatch.players.size())) return "Rotaldo";
	return m_engineMatch.players[player].name;
	}

void WMPGLivePanel::DrawContent()
	{
	PollRefresh();

	const WMPGMercatoEngine& engine = m_state.engine;
	if (!engine.HasData())
		{
		ImGui::TextDisabled("Aucune donnee chargee.");
		return;
		}

	const auto& matchDay = engine.GetDataSet().matchDay;
	if (!matchDay)
		{
		ImGui::TextDisabled("Suivi de match indisponible (simulation ou ligue sans token).");
		return;
		}

	if (m_generation != m_state.dataGeneration)
		{
		m_generation = m_state.dataGeneration;
		m_match.reset();
		m_error.clear();
		m_lastUpdate.clear();
		if (matchDay->liveMatch)
			{
			SetMatch(*matchDay->liveMatch);
			m_lastUpdate = Now();
			m_lastRefresh = std::chrono::steady_clock::now();
			}
		}

	if (!m_match)
		{
		ImGui::TextDisabled("Aucun match en cours ni joue pour l'instant.");
		return;
		}

	const bool finished = m_match->status == WMPGDivisionMatchStatus::Finished;

	// Rafraichissement.
	ImGui::BeginDisabled(m_future.valid());
	if (ImGui::Button("Rafraichir"))
		StartRefresh();
	ImGui::EndDisabled();

	if (!finished)
		{
		ImGui::SameLine();
		ImGui::Checkbox("Auto", &m_autoRefresh);
		ImGui::SameLine();
		ImGui::SetNextItemWidth(80.0f);
		ImGui::InputInt("s##RefreshSeconds", &m_refreshSeconds, 0);
		m_refreshSeconds = std::max(15, m_refreshSeconds);

		if (m_autoRefresh && std::chrono::steady_clock::now() - m_lastRefresh > std::chrono::seconds(m_refreshSeconds))
			StartRefresh();
		}

	ImGui::SameLine();
	if (m_future.valid()) ImGui::TextDisabled("Mise a jour...");
	else if (!m_lastUpdate.empty()) ImGui::TextDisabled("Donnees de %s", m_lastUpdate.c_str());

	if (!m_error.empty())
		ImGui::TextColored(COLOR_BAD, "%s", m_error.c_str());

	DrawScore();

	ImGui::Separator();

	const WMPGMatchDay& day = *matchDay;
	const float width = ImGui::GetContentRegionAvail().x;
	const bool sideBySide = width > 1100.0f;

	if (sideBySide && ImGui::BeginTable("##Teams", 2, ImGuiTableFlags_SizingStretchSame))
		{
		ImGui::TableNextRow();
		ImGui::TableSetColumnIndex(0);
		DrawTeam("##Home", m_result.home, m_engineMatch.home, day.TeamName(m_engineMatch.home.teamId));
		ImGui::TableSetColumnIndex(1);
		DrawTeam("##Away", m_result.away, m_engineMatch.away, day.TeamName(m_engineMatch.away.teamId));
		ImGui::EndTable();
		}
	else
		{
		DrawTeam("##Home", m_result.home, m_engineMatch.home, day.TeamName(m_engineMatch.home.teamId));
		ImGui::Spacing();
		DrawTeam("##Away", m_result.away, m_engineMatch.away, day.TeamName(m_engineMatch.away.teamId));
		}

	if (ImGui::CollapsingHeader("Deroulement", ImGuiTreeNodeFlags_DefaultOpen))
		{
		for (const std::string& event : m_result.home.events) ImGui::BulletText("[%s] %s", day.TeamName(m_engineMatch.home.teamId).c_str(), event.c_str());
		for (const std::string& event : m_result.away.events) ImGui::BulletText("[%s] %s", day.TeamName(m_engineMatch.away.teamId).c_str(), event.c_str());
		}

	if (!m_match->realMatchPeriods.empty() && ImGui::CollapsingHeader("Matchs reels"))
		{
		int done = 0;
		for (const auto& [id, period] : m_match->realMatchPeriods)
			if (period == "fullTime" || period == "finished" || period == "ended" || period == "afterPenalties")
				done++;
		ImGui::Text("%d / %d matchs termines", done, static_cast<int>(m_match->realMatchPeriods.size()));
		}
	}

void WMPGLivePanel::DrawScore()
	{
	const WMPGMatchDay& day = *m_state.engine.GetDataSet().matchDay;
	const std::string home = day.TeamName(m_engineMatch.home.teamId);
	const std::string away = day.TeamName(m_engineMatch.away.teamId);

	const char* status = m_match->status == WMPGDivisionMatchStatus::Finished ? "Termine"
		: m_match->status == WMPGDivisionMatchStatus::Live ? "En cours" : "A venir";

	ImGui::Text("J%d - %s", m_match->divisionGameweek, status);

	ImGui::SetWindowFontScale(1.6f);
	ImGui::Text("%s  %d - %d  %s", home.c_str(), m_result.home.score, m_result.away.score, away.c_str());
	ImGui::SetWindowFontScale(1.0f);

	const int pending = m_result.home.pendingPlayers + m_result.away.pendingPlayers;
	if (pending > 0)
		ImGui::TextColored(COLOR_PENDING, "Score provisoire : %d joueur(s) sans note pour l'instant (leur match n'est pas termine ou pas commence).", pending);

	if (m_match->serverHomeScore && m_match->serverAwayScore && m_match->status != WMPGDivisionMatchStatus::Finished)
		ImGui::TextDisabled("Score affiche par MPG en direct : %d - %d (buts reels des titulaires seulement, avant remplacements et buts MPG)",
			*m_match->serverHomeScore, *m_match->serverAwayScore);
	else if (m_match->serverHomeScore && m_match->serverAwayScore)
		{
		const bool same = *m_match->serverHomeScore == m_result.home.score && *m_match->serverAwayScore == m_result.away.score;
		if (same) ImGui::TextDisabled("Score MPG officiel : %d - %d", *m_match->serverHomeScore, *m_match->serverAwayScore);
		else ImGui::TextColored(COLOR_WARNING, "Score MPG officiel : %d - %d (different du calcul)", *m_match->serverHomeScore, *m_match->serverAwayScore);
		}
	}

void WMPGLivePanel::DrawTeam(const char* id, const WMPGTeamResult& team, const WMPGTeamSheet& sheet, const std::string& teamName)
	{
	ImGui::Text("%s (%s)", teamName.c_str(), sheet.composition.c_str());
	ImGui::SameLine();
	ImGui::TextDisabled("moyenne %.2f", team.average);

	if (team.effectiveBonus != WMPGBonus::None)
		{
		ImGui::SameLine();
		ImGui::TextColored(COLOR_GOOD, "%s%s", WMPGBonusName(team.effectiveBonus), team.bonusStolen ? " (vole par Miroir)" : "");
		}
	else if (sheet.bonus != WMPGBonus::None)
		{
		ImGui::SameLine();
		ImGui::TextColored(COLOR_BAD, "%s perdu", WMPGBonusName(sheet.bonus));
		}

	ImGui::TextDisabled("Buts : %d reel(s), %d MPG - CSC concedes : %d (+%d par les Rotaldos) - buts adverses annules : %d (Arret MPG), %d (Valise)",
		team.realGoals, team.mpgGoals, team.ownGoalsConceded, team.rotaldoOwnGoals, team.keeperSaves, team.valiseCancels);

	const ImGuiTableFlags flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_Borders | ImGuiTableFlags_SizingFixedFit;
	if (!ImGui::BeginTable(id, 8, flags))
		return;

	ImGui::TableSetupColumn("Poste");
	ImGui::TableSetupColumn("Joueur", ImGuiTableColumnFlags_WidthStretch);
	ImGui::TableSetupColumn("Note");
	ImGui::TableSetupColumn("Bonus");
	ImGui::TableSetupColumn("Finale");
	ImGui::TableSetupColumn("Buts");
	ImGui::TableSetupColumn("But MPG");
	ImGui::TableSetupColumn("Info");
	ImGui::TableHeadersRow();

	for (std::size_t i = 0; i < team.lineup.size(); ++i)
		{
		const WMPGLineupEntry& entry = team.lineup[i];
		const bool rotaldo = entry.origin == WMPGLineupOrigin::Rotaldo;
		const WMPGMatchPlayer* player = entry.player >= 0 && entry.player < static_cast<int>(m_engineMatch.players.size()) ? &m_engineMatch.players[entry.player] : nullptr;

		ImGui::TableNextRow();
		ImGui::PushID(static_cast<int>(i));

		ImGui::TableSetColumnIndex(0);
		ImGui::TextUnformatted(WMPGPositionShortName(entry.line));

		ImGui::TableSetColumnIndex(1);
		std::string name = rotaldo ? "Rotaldo" : Name(entry.player);
		if (entry.player >= 0 && entry.player == sheet.captain) name += " (C)";
		if (rotaldo) ImGui::TextColored(COLOR_BAD, "%s", name.c_str());
		else
			{
			const auto index = player ? m_state.FindPlayerIndex(player->id) : std::nullopt;
			if (ImGui::Selectable(name.c_str(), index && m_state.selectedPlayer == index, ImGuiSelectableFlags_SpanAllColumns) && index)
				m_state.selectedPlayer = index;
			}

		ImGui::TableSetColumnIndex(2);
		if (entry.pending) ImGui::TextColored(COLOR_PENDING, "...");
		else ImGui::TextColored(RatingColor(entry.rating), "%.1f", entry.rating);

		ImGui::TableSetColumnIndex(3);
		if (std::abs(entry.bonus) > 1e-9)
			{
			ImGui::TextColored(entry.bonus > 0.0 ? COLOR_GOOD : COLOR_BAD, "%+.1f", entry.bonus);
			if (ImGui::IsItemHovered())
				{
				std::string detail;
				char line[64];
				auto add = [&](const char* label, double value)
					{
					if (std::abs(value) < 1e-9) return;
					snprintf(line, sizeof(line), "%s : %+.1f\n", label, value);
					detail += line;
					};
				add("Defense", entry.defenseBonus);
				add("Capitaine", entry.captainBonus);
				add("Bonus", entry.specialBonus);
				add("Changement de poste", entry.positionPenalty);
				ImGui::SetTooltip("%s", detail.c_str());
				}
			}

		ImGui::TableSetColumnIndex(4);
		if (entry.pending) ImGui::TextColored(COLOR_PENDING, "...");
		else ImGui::TextColored(RatingColor(entry.finalRating), "%.1f", entry.finalRating);

		ImGui::TableSetColumnIndex(5);
		if (entry.goals > 0 || entry.canceledGoals > 0)
			{
			ImGui::Text("%d", entry.goals);
			if (entry.canceledGoals > 0)
				{
				ImGui::SameLine();
				ImGui::TextColored(COLOR_BAD, "(%d annule)", entry.canceledGoals);
				}
			}

		ImGui::TableSetColumnIndex(6);
		if (entry.mpgGoal && !entry.mpgGoalCanceled) ImGui::TextColored(COLOR_GOOD, "BUT MPG");
		else if (entry.mpgGoal) ImGui::TextColored(COLOR_BAD, "annule");
		else if (entry.linesToPass > 0 && !entry.pending && entry.goals == 0 && !rotaldo)
			ImGui::TextDisabled("%d / %d", entry.linesPassed, entry.linesToPass);

		ImGui::TableSetColumnIndex(7);
		std::string info = OriginName(entry.origin);
		if (entry.replaced >= 0 && entry.origin != WMPGLineupOrigin::Starter)
			info += " de " + Name(entry.replaced);
		if (player && entry.pending && !player->matchTime.empty())
			info += (info.empty() ? "" : ", ") + player->matchTime;
		ImGui::TextDisabled("%s", info.c_str());

		ImGui::PopID();
		}

	ImGui::EndTable();
	}
