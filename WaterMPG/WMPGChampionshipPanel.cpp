#include "WMPGChampionshipPanel.h"

#include "WMPGAppState.h"

#include <imgui.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace
	{
	const ImVec4 COLOR_WIN(0.35f, 0.80f, 0.40f, 1.0f);
	const ImVec4 COLOR_DRAW(0.70f, 0.70f, 0.70f, 1.0f);
	const ImVec4 COLOR_LOSS(0.95f, 0.40f, 0.35f, 1.0f);
	const ImVec4 COLOR_STATUS(1.0f, 0.45f, 0.35f, 1.0f);
	const ImVec4 COLOR_MINE(0.45f, 0.75f, 1.0f, 1.0f);

	const char* ChampionshipName(int id)
		{
		switch (id)
			{
			case 1: return "Ligue 1";
			case 2: return "Premier League";
			case 3: return "Liga";
			case 4: return "Ligue 2";
			case 5: return "Serie A";
			case 6: return "Ligue des champions";
			case 7: return "Ligue Super";
			default: return "Championnat";
			}
		}

	// Championnat reel d'un club : le sien en Ligue Super, sinon celui de la competition.
	int ClubChampionship(const WMPGMercatoDataSet& data, const WMPGClubProfile& club)
		{
		return club.realChampionshipId > 0 ? club.realChampionshipId : std::atoi(data.league.championshipId.c_str());
		}

	// Journee affichee : celle du championnat reel.
	int FixtureGameweek(const WMPGFixture& fixture) { return fixture.realGameweek > 0 ? fixture.realGameweek : fixture.gameweek; }

	struct Result
		{
		const WMPGFixture* fixture = nullptr;
		bool home = true;
		int goalsFor = 0, goalsAgainst = 0;
		char Letter() const { return goalsFor > goalsAgainst ? 'V' : goalsFor == goalsAgainst ? 'N' : 'D'; }
		};

	struct Row
		{
		std::string club;
		int played = 0, won = 0, drawn = 0, lost = 0, goalsFor = 0, goalsAgainst = 0;
		int homePlayed = 0, homeFor = 0, homeAgainst = 0, homePoints = 0;
		int awayPlayed = 0, awayFor = 0, awayAgainst = 0, awayPoints = 0;
		std::vector<Result> results;   // Du plus ancien au plus recent.
		int Points() const { return 3 * won + drawn; }
		int Difference() const { return goalsFor - goalsAgainst; }
		};

	struct Table
		{
		std::vector<Row> rows;                         // Classement.
		std::vector<const WMPGFixture*> fixtures;      // Matchs du championnat, ordre chronologique.
		const Row* Find(const std::string& club) const
			{
			for (const Row& row : rows) if (row.club == club) return &row;
			return nullptr;
			}
		int Rank(const std::string& club) const
			{
			for (std::size_t i = 0; i < rows.size(); ++i) if (rows[i].club == club) return static_cast<int>(i) + 1;
			return 0;
			}
		};

	bool Chronological(const WMPGFixture* a, const WMPGFixture* b)
		{
		if (FixtureGameweek(*a) != FixtureGameweek(*b)) return FixtureGameweek(*a) < FixtureGameweek(*b);
		return a->date < b->date;
		}

	// Classement d'un championnat reel : 3 points la victoire, 1 le nul ; departage par difference de buts,
	// buts marques, puis nom.
	Table BuildTable(const WMPGMercatoDataSet& data, int championship)
		{
		Table table;
		std::map<std::string, Row> rows;
		for (const auto& [id, club] : data.clubs)
			if (ClubChampionship(data, club) == championship) rows[id].club = id;
		for (const WMPGFixture& fixture : data.fixtures)
			{
			if (!rows.count(fixture.homeClubId) || !rows.count(fixture.awayClubId)) continue;
			if (fixture.championshipId > 0 && fixture.championshipId != championship) continue;
			table.fixtures.push_back(&fixture);
			}
		std::sort(table.fixtures.begin(), table.fixtures.end(), Chronological);
		for (const WMPGFixture* fixture : table.fixtures)
			{
			if (!fixture->IsPlayed()) continue;
			for (const bool home : { true, false })
				{
				Row& row = rows[home ? fixture->homeClubId : fixture->awayClubId];
				Result result{ fixture, home, home ? *fixture->homeScore : *fixture->awayScore, home ? *fixture->awayScore : *fixture->homeScore };
				const int points = result.goalsFor > result.goalsAgainst ? 3 : result.goalsFor == result.goalsAgainst ? 1 : 0;
				row.played++;
				row.won += points == 3;
				row.drawn += points == 1;
				row.lost += points == 0;
				row.goalsFor += result.goalsFor;
				row.goalsAgainst += result.goalsAgainst;
				(home ? row.homePlayed : row.awayPlayed)++;
				(home ? row.homeFor : row.awayFor) += result.goalsFor;
				(home ? row.homeAgainst : row.awayAgainst) += result.goalsAgainst;
				(home ? row.homePoints : row.awayPoints) += points;
				row.results.push_back(result);
				}
			}
		for (auto& [id, row] : rows) table.rows.push_back(std::move(row));
		std::sort(table.rows.begin(), table.rows.end(), [&](const Row& a, const Row& b)
			{
			if (a.Points() != b.Points()) return a.Points() > b.Points();
			if (a.Difference() != b.Difference()) return a.Difference() > b.Difference();
			if (a.goalsFor != b.goalsFor) return a.goalsFor > b.goalsFor;
			return data.GetClubName(a.club) < data.GetClubName(b.club);
			});
		return table;
		}

	ImVec4 ResultColor(char letter) { return letter == 'V' ? COLOR_WIN : letter == 'N' ? COLOR_DRAW : COLOR_LOSS; }

	// Cinq derniers resultats (le plus recent a droite), score en infobulle.
	void DrawForm(const WMPGMercatoDataSet& data, const Row& row, std::size_t count = 5)
		{
		const std::size_t first = row.results.size() > count ? row.results.size() - count : 0;
		for (std::size_t i = first; i < row.results.size(); ++i)
			{
			const Result& result = row.results[i];
			if (i > first) ImGui::SameLine(0.0f, 2.0f);
			const char letter[2] = { result.Letter(), '\0' };
			ImGui::TextColored(ResultColor(result.Letter()), "%s", letter);
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("J%d %s %s : %d-%d", FixtureGameweek(*result.fixture), result.home ? "contre" : "a",
					data.GetClubName(result.home ? result.fixture->awayClubId : result.fixture->homeClubId).c_str(), result.goalsFor, result.goalsAgainst);
			}
		}

	std::string PerMatch(int total, int matches)
		{
		if (matches <= 0) return "-";
		char text[32];
		std::snprintf(text, sizeof(text), "%.2f", static_cast<double>(total) / matches);
		return text;
		}

	// Coach MPG qui possede le joueur dans la ligue chargee ("" : libre ou inconnu).
	std::string Owner(const WMPGMercatoDataSet& data, const std::string& playerId, bool& mine)
		{
		mine = false;
		if (data.matchDay)
			{
			for (const auto& [id, team] : data.matchDay->teams)
				if (std::find(team.squad.begin(), team.squad.end(), playerId) != team.squad.end())
					{
					mine = id == data.matchDay->myTeamId;
					return team.name;
					}
			return "";
			}
		for (const WMPGOwnedPlayer& owned : data.mercato.ownedPlayers)
			if (owned.playerId == playerId) { mine = true; return "Moi"; }
		if (std::find(data.mercato.unavailablePlayerIds.begin(), data.mercato.unavailablePlayerIds.end(), playerId) != data.mercato.unavailablePlayerIds.end())
			return "Pris";
		return "";
		}
	}

WMPGChampionshipPanel::WMPGChampionshipPanel(WMPGAppState& state)
	: Water::WUIPanel("ChampionshipPanel", "Championnats", true),
	m_state(state)
	{
	}

void WMPGChampionshipPanel::DrawContent()
	{
	const WMPGMercatoEngine& engine = m_state.engine;
	if (!engine.HasData())
		{
		ImGui::TextDisabled("Chargez une competition.");
		return;
		}
	const WMPGMercatoDataSet& data = engine.GetDataSet();

	// Championnats reels presents dans les donnees.
	std::set<int> championships;
	for (const auto& [id, club] : data.clubs) championships.insert(ClubChampionship(data, club));
	if (championships.empty())
		{
		ImGui::TextDisabled("Aucun club dans les donnees chargees.");
		return;
		}
	if (m_generation != m_state.dataGeneration || !championships.count(m_championship))
		{
		m_generation = m_state.dataGeneration;
		if (!championships.count(m_championship)) m_championship = *championships.begin();
		if (!data.clubs.count(m_club)) m_club.clear();
		}

	if (championships.size() > 1)
		{
		ImGui::SetNextItemWidth(ImGui::GetFontSize() * 12.0f);
		if (ImGui::BeginCombo("Championnat", ChampionshipName(m_championship)))
			{
			for (const int id : championships)
				if (ImGui::Selectable(ChampionshipName(id), id == m_championship))
					{
					m_championship = id;
					m_club.clear();
					}
			ImGui::EndCombo();
			}
		}
	else
		ImGui::TextUnformatted(ChampionshipName(m_championship));

	const Table table = BuildTable(data, m_championship);
	int lastPlayed = 0;
	for (const WMPGFixture* fixture : table.fixtures)
		if (fixture->IsPlayed()) lastPlayed = std::max(lastPlayed, FixtureGameweek(*fixture));
	ImGui::SameLine();
	ImGui::TextDisabled("- %zu clubs, matchs joues jusqu'a la J%d. Cliquez sur un club pour son detail.", table.rows.size(), lastPlayed);

	// --- Classement ---
	const float rowHeight = ImGui::GetTextLineHeightWithSpacing() + 2.0f;
	const float tableHeight = std::min(rowHeight * (table.rows.size() + 1.5f), ImGui::GetContentRegionAvail().y * (m_club.empty() ? 1.0f : 0.45f));
	const ImGuiTableFlags flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingFixedFit;
	if (ImGui::BeginTable("##ChampionshipTable", 15, flags, ImVec2(0.0f, tableHeight)))
		{
		ImGui::TableSetupScrollFreeze(0, 1);
		ImGui::TableSetupColumn("#");
		ImGui::TableSetupColumn("Club", ImGuiTableColumnFlags_WidthStretch);
		for (const char* name : { "Pts", "J", "V", "N", "D", "BP", "BC", "Diff", "BP/m", "BC/m", "Dom.", "Ext." })
			ImGui::TableSetupColumn(name);
		ImGui::TableSetupColumn("Forme");
		ImGui::TableHeadersRow();
		for (std::size_t i = 0; i < table.rows.size(); ++i)
			{
			const Row& row = table.rows[i];
			ImGui::TableNextRow();
			ImGui::TableNextColumn();
			ImGui::Text("%zu", i + 1);
			ImGui::TableNextColumn();
			if (ImGui::Selectable((data.GetClubName(row.club) + "##" + row.club).c_str(), row.club == m_club, ImGuiSelectableFlags_SpanAllColumns))
				m_club = row.club == m_club ? std::string() : row.club;
			ImGui::TableNextColumn(); ImGui::Text("%d", row.Points());
			ImGui::TableNextColumn(); ImGui::Text("%d", row.played);
			ImGui::TableNextColumn(); ImGui::Text("%d", row.won);
			ImGui::TableNextColumn(); ImGui::Text("%d", row.drawn);
			ImGui::TableNextColumn(); ImGui::Text("%d", row.lost);
			ImGui::TableNextColumn(); ImGui::Text("%d", row.goalsFor);
			ImGui::TableNextColumn(); ImGui::Text("%d", row.goalsAgainst);
			ImGui::TableNextColumn(); ImGui::Text("%+d", row.Difference());
			ImGui::TableNextColumn(); ImGui::TextUnformatted(PerMatch(row.goalsFor, row.played).c_str());
			ImGui::TableNextColumn(); ImGui::TextUnformatted(PerMatch(row.goalsAgainst, row.played).c_str());
			ImGui::TableNextColumn(); ImGui::Text("%d pts", row.homePoints);
			if (ImGui::IsItemHovered()) ImGui::SetTooltip("Domicile : %d match(s), %d-%d", row.homePlayed, row.homeFor, row.homeAgainst);
			ImGui::TableNextColumn(); ImGui::Text("%d pts", row.awayPoints);
			if (ImGui::IsItemHovered()) ImGui::SetTooltip("Exterieur : %d match(s), %d-%d", row.awayPlayed, row.awayFor, row.awayAgainst);
			ImGui::TableNextColumn(); DrawForm(data, row);
			}
		ImGui::EndTable();
		}

	const WMPGClubProfile* club = data.FindClub(m_club);
	const Row* row = table.Find(m_club);
	if (!club || !row) return;

	// --- Detail du club ---
	ImGui::Separator();
	ImGui::BeginChild("##ClubDetail");
	ImGui::Text("%s", club->name.c_str());
	ImGui::SameLine();
	ImGui::TextDisabled("%de, %d pts en %d matchs (%d-%d-%d), buts %d-%d", table.Rank(m_club), row->Points(), row->played, row->won, row->drawn, row->lost, row->goalsFor, row->goalsAgainst);
	if (const auto elo = club->CurrentElo())
		{
		ImGui::SameLine();
		ImGui::TextDisabled("- Elo %.0f", *elo);
		}
	ImGui::Text("Par match : %s marques, %s encaisses ; domicile %s-%s (%s pts/m), exterieur %s-%s (%s pts/m)",
		PerMatch(row->goalsFor, row->played).c_str(), PerMatch(row->goalsAgainst, row->played).c_str(),
		PerMatch(row->homeFor, row->homePlayed).c_str(), PerMatch(row->homeAgainst, row->homePlayed).c_str(), PerMatch(row->homePoints, row->homePlayed).c_str(),
		PerMatch(row->awayFor, row->awayPlayed).c_str(), PerMatch(row->awayAgainst, row->awayPlayed).c_str(), PerMatch(row->awayPoints, row->awayPlayed).c_str());
	if (club->previousSeason && club->previousSeason->Matches() > 0)
		ImGui::TextDisabled("Saison precedente : %s marques, %s encaisses par match (%d matchs)",
			PerMatch(club->previousSeason->GoalsFor(), club->previousSeason->Matches()).c_str(),
			PerMatch(club->previousSeason->GoalsAgainst(), club->previousSeason->Matches()).c_str(), club->previousSeason->Matches());

	// Derniers resultats et prochains matchs, cote a cote.
	if (ImGui::BeginTable("##ClubMatches", 2, ImGuiTableFlags_SizingStretchSame))
		{
		ImGui::TableNextRow();
		ImGui::TableNextColumn();
		ImGui::TextDisabled("Derniers resultats");
		const std::size_t first = row->results.size() > 6 ? row->results.size() - 6 : 0;
		for (std::size_t i = row->results.size(); i-- > first;)
			{
			const Result& result = row->results[i];
			const std::string opponent = result.home ? result.fixture->awayClubId : result.fixture->homeClubId;
			ImGui::TextColored(ResultColor(result.Letter()), "%c", result.Letter());
			ImGui::SameLine();
			ImGui::Text("J%-2d %s %s %d-%d", FixtureGameweek(*result.fixture), result.home ? "dom." : "ext.", data.GetClubName(opponent).c_str(), result.goalsFor, result.goalsAgainst);
			ImGui::SameLine();
			ImGui::TextDisabled("(%de)", table.Rank(opponent));
			}
		ImGui::TableNextColumn();
		ImGui::TextDisabled("Prochains matchs");
		int shown = 0;
		for (const WMPGFixture* fixture : table.fixtures)
			{
			if (fixture->IsPlayed() || (fixture->homeClubId != m_club && fixture->awayClubId != m_club)) continue;
			const bool home = fixture->homeClubId == m_club;
			const std::string opponent = home ? fixture->awayClubId : fixture->homeClubId;
			ImGui::Text("J%-2d %s %s", FixtureGameweek(*fixture), home ? "dom." : "ext.", data.GetClubName(opponent).c_str());
			ImGui::SameLine();
			ImGui::TextDisabled("(%de)", table.Rank(opponent));
			if (++shown == 6) break;
			}
		if (shown == 0) ImGui::TextDisabled("-");
		ImGui::EndTable();
		}

	// --- Effectif ---
	ImGui::Spacing();
	ImGui::TextDisabled("Effectif");
	ImGui::SameLine();
	ImGui::Checkbox("Saison precedente", &m_previousSeason);
	if (ImGui::IsItemHovered()) ImGui::SetTooltip("Statistiques des joueurs : saison precedente (tous clubs) au lieu de la saison en cours.");
	const bool evaluated = engine.HasResults() && engine.GetEvaluations().size() == data.players.size();

	struct PlayerRow { std::size_t index; const WMPGPlayerProfile* player; const WMPGPlayerSeasonStats* season; const WMPGPlayerEvaluation* evaluation; std::string owner; bool mine; };
	std::vector<PlayerRow> players;
	for (std::size_t i = 0; i < data.players.size(); ++i)
		{
		const WMPGPlayerProfile& player = data.players[i];
		if (player.clubId != m_club) continue;
		const WMPGPlayerSeasonStats* season = m_previousSeason ? (player.previousSeason ? &*player.previousSeason : nullptr) : &player.currentSeason;
		PlayerRow entry{ i, &player, season, evaluated ? &engine.GetEvaluations()[i] : nullptr, {}, false };
		entry.owner = Owner(data, player.id, entry.mine);
		players.push_back(std::move(entry));
		}

	enum Column { NAME, POSITION, QUOTATION, STATUS, OWNER, PLAYED, STARTED, MINUTES, RATING, GOALS, GOALS_PER_MATCH, ASSISTS, CLEAN_SHEETS, START_PROBABILITY, EXPECTED_RATING, COLUMN_COUNT };
	const ImGuiTableFlags squadFlags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingFixedFit
		| ImGuiTableFlags_Sortable | ImGuiTableFlags_SortMulti | ImGuiTableFlags_Resizable | ImGuiTableFlags_Hideable;
	if (ImGui::BeginTable("##ClubSquad", COLUMN_COUNT, squadFlags))
		{
		ImGui::TableSetupScrollFreeze(1, 1);
		ImGui::TableSetupColumn("Joueur", ImGuiTableColumnFlags_WidthStretch | ImGuiTableColumnFlags_NoHide, 0.0f, NAME);
		ImGui::TableSetupColumn("Poste", ImGuiTableColumnFlags_DefaultSort, 0.0f, POSITION);
		ImGui::TableSetupColumn("Cote", ImGuiTableColumnFlags_PreferSortDescending, 0.0f, QUOTATION);
		ImGui::TableSetupColumn("Statut", 0, 0.0f, STATUS);
		ImGui::TableSetupColumn("Coach MPG", 0, 0.0f, OWNER);
		ImGui::TableSetupColumn("Joues", ImGuiTableColumnFlags_PreferSortDescending, 0.0f, PLAYED);
		ImGui::TableSetupColumn("Titu", ImGuiTableColumnFlags_PreferSortDescending, 0.0f, STARTED);
		ImGui::TableSetupColumn("Min", ImGuiTableColumnFlags_PreferSortDescending, 0.0f, MINUTES);
		ImGui::TableSetupColumn("Note moy.", ImGuiTableColumnFlags_PreferSortDescending, 0.0f, RATING);
		ImGui::TableSetupColumn("Buts", ImGuiTableColumnFlags_PreferSortDescending, 0.0f, GOALS);
		ImGui::TableSetupColumn("Buts/m", ImGuiTableColumnFlags_PreferSortDescending, 0.0f, GOALS_PER_MATCH);
		ImGui::TableSetupColumn("Passes", ImGuiTableColumnFlags_PreferSortDescending, 0.0f, ASSISTS);
		ImGui::TableSetupColumn("Clean sh.", ImGuiTableColumnFlags_PreferSortDescending, 0.0f, CLEAN_SHEETS);
		ImGui::TableSetupColumn("P(titu)", ImGuiTableColumnFlags_PreferSortDescending, 0.0f, START_PROBABILITY);
		ImGui::TableSetupColumn("Note prevue", ImGuiTableColumnFlags_PreferSortDescending, 0.0f, EXPECTED_RATING);
		ImGui::TableHeadersRow();

		// Tri (secondaire : cote decroissante).
		auto value = [](const PlayerRow& row, int column) -> double
			{
			const WMPGPlayerSeasonStats* s = row.season;
			switch (column)
				{
				case POSITION: return static_cast<double>(row.player->position);
				case QUOTATION: return row.player->quotation;
				case STATUS: return static_cast<double>(row.player->availability);
				case PLAYED: return s ? s->matchesPlayed : -1.0;
				case STARTED: return s ? s->matchesStarted : -1.0;
				case MINUTES: return s ? s->minutes : -1.0;
				case RATING: return s && s->averageRating ? *s->averageRating : -1.0;
				case GOALS: return s ? s->goals : -1.0;
				case GOALS_PER_MATCH: return s && s->matchesPlayed > 0 ? static_cast<double>(s->goals) / s->matchesPlayed : -1.0;
				case ASSISTS: return s ? s->assists : -1.0;
				case CLEAN_SHEETS: return s ? s->cleanSheets : -1.0;
				case START_PROBABILITY: return row.evaluation ? row.evaluation->startProbability : -1.0;
				case EXPECTED_RATING: return row.evaluation ? row.evaluation->expectedRating : -1.0;
				default: return 0.0;
				}
			};
		if (const ImGuiTableSortSpecs* specs = ImGui::TableGetSortSpecs(); specs && specs->SpecsCount > 0)
			std::stable_sort(players.begin(), players.end(), [&](const PlayerRow& a, const PlayerRow& b)
				{
				for (int i = 0; i < specs->SpecsCount; ++i)
					{
					const ImGuiTableColumnSortSpecs& spec = specs->Specs[i];
					int order = 0;
					if (spec.ColumnUserID == NAME) order = a.player->lastName.compare(b.player->lastName);
					else if (spec.ColumnUserID == OWNER) order = a.owner.compare(b.owner);
					else
						{
						const double va = value(a, spec.ColumnUserID), vb = value(b, spec.ColumnUserID);
						order = va < vb ? -1 : va > vb ? 1 : 0;
						}
					if (order != 0) return spec.SortDirection == ImGuiSortDirection_Ascending ? order < 0 : order > 0;
					}
				return a.player->quotation > b.player->quotation;
				});

		for (const PlayerRow& entry : players)
			{
			const WMPGPlayerProfile& player = *entry.player;
			const WMPGPlayerSeasonStats* s = entry.season;
			ImGui::TableNextRow();
			ImGui::TableNextColumn();
			const bool selected = m_state.selectedPlayer && *m_state.selectedPlayer == entry.index;
			if (entry.mine) ImGui::PushStyleColor(ImGuiCol_Text, COLOR_MINE);
			if (ImGui::Selectable((player.GetDisplayName() + "##" + player.id).c_str(), selected, ImGuiSelectableFlags_SpanAllColumns))
				m_state.selectedPlayer = entry.index;
			if (entry.mine) ImGui::PopStyleColor();
			ImGui::TableNextColumn(); ImGui::TextUnformatted(WMPGPositionShortName(player.position));
			ImGui::TableNextColumn(); ImGui::Text("%d", player.quotation);
			ImGui::TableNextColumn();
			if (const char* status = WMPGAvailabilityName(player.availability); *status != '\0')
				ImGui::TextColored(COLOR_STATUS, "%s%s", status, player.mpgAvailability && *player.mpgAvailability != player.availability ? " (corrige)" : "");
			ImGui::TableNextColumn();
			if (entry.mine) ImGui::TextColored(COLOR_MINE, "%s", entry.owner.c_str());
			else ImGui::TextUnformatted(entry.owner.c_str());
			auto integer = [&](int number, bool known) { if (known) ImGui::Text("%d", number); else ImGui::TextDisabled("-"); };
			const bool known = s && s->HasData();
			ImGui::TableNextColumn();
			if (known) ImGui::Text("%d/%d", s->matchesPlayed, s->clubMatches); else ImGui::TextDisabled("-");
			ImGui::TableNextColumn(); integer(s ? s->matchesStarted : 0, known);
			ImGui::TableNextColumn(); integer(s ? s->minutes : 0, known);
			ImGui::TableNextColumn();
			if (s && s->averageRating) ImGui::Text("%.2f", *s->averageRating); else ImGui::TextDisabled("-");
			ImGui::TableNextColumn(); integer(s ? s->goals : 0, known);
			if (known && s->penaltyGoals > 0 && ImGui::IsItemHovered()) ImGui::SetTooltip("Dont %d penalty(s)", s->penaltyGoals);
			ImGui::TableNextColumn();
			if (known && s->matchesPlayed > 0) ImGui::Text("%.2f", static_cast<double>(s->goals) / s->matchesPlayed); else ImGui::TextDisabled("-");
			ImGui::TableNextColumn(); integer(s ? s->assists : 0, known);
			ImGui::TableNextColumn(); integer(s ? s->cleanSheets : 0, known);
			ImGui::TableNextColumn();
			if (entry.evaluation) ImGui::Text("%.0f%%", 100.0 * entry.evaluation->startProbability); else ImGui::TextDisabled("-");
			ImGui::TableNextColumn();
			if (entry.evaluation && entry.evaluation->expectedRating > 0.0) ImGui::Text("%.2f", entry.evaluation->expectedRating); else ImGui::TextDisabled("-");
			}
		ImGui::EndTable();
		}
	ImGui::EndChild();
	}
