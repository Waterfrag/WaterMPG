#include "WMPGSquadPanel.h"

#include "WMPGAppState.h"
#include "WMPGDistributionView.h"

#include <imgui.h>

#include <cstdio>
#include <string>
#include <vector>

WMPGSquadPanel::WMPGSquadPanel(WMPGAppState& state)
	: Water::WUIPanel("SquadPanel", "Effectif optimal", false),
	m_state(state)
	{
	}

void WMPGSquadPanel::DrawContent()
	{
	WMPGMercatoEngine& engine = m_state.engine;

	if (!engine.HasData())
		{
		ImGui::TextDisabled("Aucune donnee chargee.");
		return;
		}

	// Optimisation seulement a la demande (bouton), jamais au chargement. Un clic pendant un calcul le relance a son retour.
	if (ImGui::Button("Optimiser"))
		engine.RunOptimizationAsync();
	if (engine.IsOptimizing())
		{
		ImGui::SameLine();
		ImGui::TextColored(ImVec4(1.0f, 0.85f, 0.3f, 1.0f), "Optimisation en cours...");
		}

	if (!engine.HasPlan())
		{
		if (!engine.IsOptimizing())
			ImGui::TextDisabled("Pas d'effectif calcule : cliquez sur Optimiser.");
		return;
		}

	const WMPGSquadPlan& plan = engine.GetPlan();
	const WMPGMercatoDataSet& dataSet = engine.GetDataSet();
	const auto& evaluations = engine.GetEvaluations();
	const auto& bids = engine.GetBids();

	// Nouveau calcul : on revient a l'effectif retenu.
	if (m_planRun != engine.GetRunCounter())
		{
		m_planRun = engine.GetRunCounter();
		m_selectedAlternative = 0;
		}
	if (m_selectedAlternative >= plan.alternatives.size())
		m_selectedAlternative = 0;

	// Effectif affiche : celui de la formation choisie dans le classement, sinon l'effectif retenu.
	const WMPGSquadAlternative* alternative = plan.alternatives.empty() ? nullptr : &plan.alternatives[m_selectedAlternative];
	const std::vector<WMPGSquadPick>& picks = alternative ? alternative->picks : plan.picks;

	ImGui::SameLine();

	if (ImGui::Button("Copier les mises"))
		{
		std::string text;
		for (const WMPGSquadPick& pick : picks)
			{
			if (pick.owned || pick.playerIndex >= dataSet.players.size()) continue;
			const WMPGPlayerProfile& player = dataSet.players[pick.playerIndex];
			text += std::string(WMPGPositionShortName(player.position)) + "\t" + player.firstName + " " + player.lastName + "\t"
				+ dataSet.GetClubName(player.clubId) + "\t" + std::to_string(pick.price) + "\n";
			}
		ImGui::SetClipboardText(text.c_str());
		}

	ImGui::SetItemTooltip("Copie la liste des joueurs a acheter et des mises conseillees (formation affichee).");

	// Explications de l'optimiseur : repliables (etat memorise par ImGui) ; ouvertes d'office si aucun effectif n'est possible.
	if (!plan.messages.empty())
		{
		if (!plan.feasible) ImGui::SetNextItemOpen(true, ImGuiCond_Once);
		const std::string header = "Explications (" + std::to_string(plan.messages.size()) + ")###SquadExplanations";
		if (ImGui::CollapsingHeader(header.c_str()))
			for (const std::string& message : plan.messages)
				ImGui::TextColored(ImVec4(1.0f, 0.6f, 0.3f, 1.0f), "%s", message.c_str());
		}

	if (!plan.feasible)
		return;

	// Classement des formations : une ligne cliquable par effectif candidat.
	if (!plan.alternatives.empty())
		{
		const ImGuiTableFlags rankingFlags = ImGuiTableFlags_RowBg | ImGuiTableFlags_Borders | ImGuiTableFlags_SizingFixedFit;
		if (ImGui::BeginTable("##Formations", 7, rankingFlags))
			{
			ImGui::TableSetupColumn("Formation", ImGuiTableColumnFlags_WidthStretch);
			ImGui::TableSetupColumn("Pts / journee");
			ImGui::TableSetupColumn("");
			ImGui::TableSetupColumn("Cout");
			ImGui::TableSetupColumn("D");
			ImGui::TableSetupColumn("M");
			ImGui::TableSetupColumn("A");
			ImGui::TableHeadersRow();

			for (std::size_t i = 0; i < plan.alternatives.size(); ++i)
				{
				const WMPGSquadAlternative& entry = plan.alternatives[i];
				ImGui::TableNextRow();
				ImGui::PushID(static_cast<int>(i));

				ImGui::TableSetColumnIndex(0);
				const std::string label = i == 0 ? entry.label + "  (retenu)" : entry.label;
				if (ImGui::Selectable(label.c_str(), m_selectedAlternative == i, ImGuiSelectableFlags_SpanAllColumns))
					m_selectedAlternative = i;

				ImGui::TableSetColumnIndex(1);
				ImGui::Text("%.3f", entry.points);
				if (!entry.distribution.Empty())
					{
					WMPGDistributionStyle style;
					style.title = "Issues des encheres : " + entry.label;
					style.valueLabel = "Points de match par journee";
					style.decimals = 3;
				style.smooth = true;
					char buffer[256];
					std::snprintf(buffer, sizeof(buffer), "%.3f pts si toutes les encheres sont remportees ; %.1f encheres sur %d remportees en moyenne, effectif complete "
						"ensuite avec les credits rendus. Chaque tirage : encheres gagnees ou perdues, autres joueurs partis chez les adversaires.", entry.idealPoints, entry.expectedWins, entry.targets);
					style.explanation = buffer;
					WMPGDistributionTooltip(entry.distribution, style);
					}
				else if (entry.targets > 0 && entry.idealPoints != entry.points && ImGui::IsItemHovered())
					ImGui::SetTooltip("%.3f pts si toutes les encheres sont remportees ; %.1f encheres sur %d remportees en moyenne, effectif complete ensuite avec les credits rendus.",
						entry.idealPoints, entry.expectedWins, entry.targets);
				ImGui::TableSetColumnIndex(2);
				if (entry.tie) ImGui::TextUnformatted("=");
				if (entry.tie && ImGui::IsItemHovered()) ImGui::SetTooltip("A egalite avec le premier : ecart inferieur a sa marge d'erreur.");
				ImGui::TableSetColumnIndex(3);
				ImGui::Text("%d", entry.totalCost);
				ImGui::TableSetColumnIndex(4);
				ImGui::Text("%d", entry.spentByPosition[1]);
				ImGui::TableSetColumnIndex(5);
				ImGui::Text("%d", entry.spentByPosition[2]);
				ImGui::TableSetColumnIndex(6);
				ImGui::Text("%d", entry.spentByPosition[3]);

				ImGui::PopID();
				}
			ImGui::EndTable();
			}

		ImGui::Text("Effectif : %s", alternative->label.c_str());
		}

	const int totalCost = alternative ? alternative->totalCost : plan.totalCost;
	const int budget = alternative ? alternative->budget : plan.budget;
	const double starterGoals = alternative ? alternative->expectedStarterGoals : plan.expectedStarterGoals;
	const auto& counts = alternative ? alternative->counts : plan.counts;
	const auto& spent = alternative ? alternative->spentByPosition : plan.spentByPosition;

	ImGui::Text("Mises : %d / %d credits   -   buts attendus des titulaires : %.1f", totalCost, budget, starterGoals);
	ImGui::TextDisabled("G %d (%d cr.)   D %d (%d cr.)   M %d (%d cr.)   A %d (%d cr.)",
		counts[0], spent[0], counts[1], spent[1], counts[2], spent[2], counts[3], spent[3]);

	const ImGuiTableFlags flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_Borders | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingFixedFit;

	if (!ImGui::BeginTable("##Squad", 9, flags))
		return;

	ImGui::TableSetupScrollFreeze(0, 1);
	ImGui::TableSetupColumn("Poste");
	ImGui::TableSetupColumn("");
	ImGui::TableSetupColumn("Joueur", ImGuiTableColumnFlags_WidthStretch);
	ImGui::TableSetupColumn("Club");
	ImGui::TableSetupColumn("Cote");
	ImGui::TableSetupColumn("Mise");
	ImGui::TableSetupColumn("Max");
	ImGui::TableSetupColumn("Note");
	ImGui::TableSetupColumn("Buts att.");
	ImGui::TableHeadersRow();

	for (const WMPGSquadPick& pick : picks)
		{
		// Garde-fou : un plan calcule sur un autre jeu de donnees aurait des indices invalides.
		if (pick.playerIndex >= dataSet.players.size() || pick.playerIndex >= evaluations.size() || pick.playerIndex >= bids.size())
			continue;

		const WMPGPlayerProfile& player = dataSet.players[pick.playerIndex];
		const WMPGPlayerEvaluation& evaluation = evaluations[pick.playerIndex];

		ImGui::TableNextRow();
		ImGui::PushID(static_cast<int>(pick.playerIndex));

		ImGui::TableSetColumnIndex(0);
		ImGui::TextUnformatted(WMPGPositionShortName(player.position));

		ImGui::TableSetColumnIndex(1);
		if (pick.owned) ImGui::TextColored(ImVec4(0.4f, 0.9f, 0.4f, 1.0f), "Possede");
		else if (pick.starter) ImGui::TextUnformatted("Titulaire");
		else ImGui::TextDisabled("Banc");

		ImGui::TableSetColumnIndex(2);
		const bool selected = m_state.selectedPlayer && *m_state.selectedPlayer == pick.playerIndex;
		if (ImGui::Selectable(player.GetDisplayName().c_str(), selected, ImGuiSelectableFlags_SpanAllColumns))
			m_state.selectedPlayer = pick.playerIndex;

		ImGui::TableSetColumnIndex(3);
		ImGui::TextUnformatted(dataSet.GetClubName(player.clubId).c_str());

		ImGui::TableSetColumnIndex(4);
		ImGui::Text("%d", player.quotation);

		ImGui::TableSetColumnIndex(5);
		if (!pick.owned && pick.winProbability < 1.0) ImGui::Text("%d (%.0f%%)", pick.price, pick.winProbability * 100.0);
		else ImGui::Text("%d", pick.price);
		if (!pick.winCurve.empty() && ImGui::BeginItemTooltip())
			{
			WMPGBidCurve curve;
			curve.title = "Chances de remporter " + player.GetDisplayName();
			curve.firstBid = player.quotation > 1 ? player.quotation : 1;
			curve.chances = pick.winCurve;
			curve.bid = pick.price;
			curve.maximum = pick.maximum;
			curve.explanation = "Estimation contre les autres coachs, egalites selon le reglage J'encheris tot (MPGStats ou modele de repli).";
			WMPGDrawBidCurve(curve);
			ImGui::EndTooltip();
			}

		ImGui::TableSetColumnIndex(6);
		if (pick.owned) ImGui::TextDisabled("-");
		else ImGui::Text("%d", pick.maximum > 0 ? pick.maximum : bids[pick.playerIndex].maximum);
		if (pick.maximum > 0 && ImGui::IsItemHovered())
			ImGui::SetTooltip("Prix de marche %d, perte s'il nous echappe %.0f credits%s%s", pick.market, pick.lossCredits,
				pick.fallback < dataSet.players.size() ? ", repli : " : "", pick.fallback < dataSet.players.size() ? dataSet.players[pick.fallback].GetDisplayName().c_str() : "");

		ImGui::TableSetColumnIndex(7);
		ImGui::Text("%.1f", evaluation.score);

		ImGui::TableSetColumnIndex(8);
		ImGui::Text("%.1f", evaluation.expectedGoals);

		ImGui::PopID();
		}

	ImGui::EndTable();
	}
