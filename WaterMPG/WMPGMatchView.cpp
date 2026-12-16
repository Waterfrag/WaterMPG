#include "WMPGMatchView.h"

#include "WMPGAppState.h"

#include <imgui.h>

#include <cmath>
#include <cstdio>

namespace
	{
	const ImVec4 COLOR_GOOD(0.4f, 0.9f, 0.4f, 1.0f);
	const ImVec4 COLOR_WARNING(1.0f, 0.6f, 0.3f, 1.0f);
	const ImVec4 COLOR_BAD(1.0f, 0.4f, 0.4f, 1.0f);
	const ImVec4 COLOR_PENDING(0.6f, 0.6f, 0.7f, 1.0f);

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

	std::string Name(const WMPGMatch& match, int player)
		{
		if (player < 0 || player >= static_cast<int>(match.players.size())) return "Rotaldo";
		return match.players[player].name;
		}
	}

void WMPGDrawMatchTeam(const char* id, const WMPGTeamResult& team, const WMPGTeamSheet& sheet, const WMPGMatch& match,
	const std::string& teamName, WMPGAppState& state)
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
		const WMPGMatchPlayer* player = entry.player >= 0 && entry.player < static_cast<int>(match.players.size()) ? &match.players[entry.player] : nullptr;

		ImGui::TableNextRow();
		ImGui::PushID(static_cast<int>(i));

		ImGui::TableSetColumnIndex(0);
		ImGui::TextUnformatted(WMPGPositionShortName(entry.line));

		ImGui::TableSetColumnIndex(1);
		std::string name = rotaldo ? "Rotaldo" : Name(match, entry.player);
		if (entry.player >= 0 && entry.player == sheet.captain) name += " (C)";
		if (rotaldo) ImGui::TextColored(COLOR_BAD, "%s", name.c_str());
		else
			{
			const auto index = player ? state.FindPlayerIndex(player->id) : std::nullopt;
			if (ImGui::Selectable(name.c_str(), index && state.selectedPlayer == index, ImGuiSelectableFlags_SpanAllColumns) && index)
				state.selectedPlayer = index;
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
			info += " de " + Name(match, entry.replaced);
		if (player && entry.pending && !player->matchTime.empty())
			info += (info.empty() ? "" : ", ") + player->matchTime;
		ImGui::TextDisabled("%s", info.c_str());

		ImGui::PopID();
		}

	ImGui::EndTable();
	}
