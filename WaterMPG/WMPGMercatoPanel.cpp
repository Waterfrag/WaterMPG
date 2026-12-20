#include "WMPGMercatoPanel.h"

#include "WMPGAppState.h"

#include <imgui.h>

#include <algorithm>
#include <cctype>
#include <string>

namespace
	{
	enum Column
		{
		ColumnStatus,
		ColumnName,
		ColumnClub,
		ColumnPosition,
		ColumnAvailability,
		ColumnQuotation,
		ColumnScore,
		ColumnStart,
		ColumnExpectedGoals,
		ColumnRating,
		ColumnCalendar,
		ColumnReliability,
		ColumnMinimum,
		ColumnTarget,
		ColumnMaximum,
		ColumnPendingBid,
		ColumnFairValue,
		ColumnMarket,
		ColumnComment,
		ColumnCount
		};

	std::string ToLower(std::string value)
		{
		std::transform(value.begin(), value.end(), value.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
		return value;
		}

	// Incertain au sens large : tout statut MPG autre que disponible (incertain, blesse, suspendu, absent).
	bool IsUncertain(const WMPGPlayerProfile& player)
		{
		return player.availability != WMPGPlayerAvailability::Available && player.availability != WMPGPlayerAvailability::Unknown;
		}

	// Commentaire "Surcote" du module de prix : valeur estimee sous la cote, joueur dans le budget du tour
	// (hors budget, le commentaire est "Hors budget a ce tour").
	bool IsOverrated(const WMPGBidRange& bid)
		{
		return bid.comment == "Surcote";
		}

	// Champ entier du contexte. Renvoie true en fin de saisie.
	bool InputContextInt(const char* label, int& value, int minimum, int maximum, const char* tooltip)
		{
		ImGui::SetNextItemWidth(ImGui::GetFontSize() * 7.0f);
		if (ImGui::InputInt(label, &value))
			value = std::clamp(value, minimum, maximum);

		const bool completed = ImGui::IsItemDeactivatedAfterEdit();

		if (tooltip != nullptr)
			ImGui::SetItemTooltip("%s", tooltip);

		return completed;
		}
	}

WMPGMercatoPanel::WMPGMercatoPanel(WMPGAppState& state)
	: Water::WUIPanel("MercatoPanel", "Mercato", false),
	m_state(state)
	{
	}

void WMPGMercatoPanel::DrawContent()
	{
	if (m_state.IsLoading())
		{
		DrawLoading();
		return;
		}

	// Echec du dernier chargement : les donnees precedentes (s'il y en a) restent affichees dessous.
	if (!m_state.loadError.empty())
		{
		ImGui::TextColored(ImVec4(1.0f, 0.4f, 0.4f, 1.0f), "Chargement impossible :");
		ImGui::TextWrapped("%s", m_state.loadError.c_str());

		if (m_state.competition && ImGui::Button("Reessayer"))
			m_state.StartLoad(*m_state.competition);

		ImGui::Separator();
		}

	if (!m_state.engine.HasData())
		{
		ImGui::TextWrapped("Selectionnez une competition dans 'Mes competitions' pour charger les joueurs.");
		return;
		}

	DrawContext();
	ImGui::Separator();
	DrawFilters();
	DrawPlayerTable();
	}

void WMPGMercatoPanel::DrawLoading()
	{
	std::string step;
	float progress = 0.0f;
	m_state.GetLoadProgress(step, progress);

	ImGui::Text("Chargement de %s...", m_state.competition ? m_state.competition->name.c_str() : "la competition");
	ImGui::ProgressBar(progress, ImVec2(-FLT_MIN, 0.0f), step.c_str());

	if (ImGui::Button("Annuler"))
		m_state.CancelLoad();
	}

void WMPGMercatoPanel::DrawContext()
	{
	WMPGMercatoDataSet& dataSet = m_state.engine.GetDataSet();
	WMPGLeagueContext& league = dataSet.league;
	WMPGMercatoState& mercato = dataSet.mercato;

	ImGui::Text("%s", league.competitionName.c_str());
	ImGui::SameLine();
	ImGui::TextDisabled("%s", dataSet.sourceDescription.c_str());

	// Offres envoyees sur MPG pour le tour en cours (lues au chargement : "Recharger" pour les mettre a jour).
	if (!mercato.pendingBids.empty())
		{
		const int committed = mercato.PendingBidsTotal();
		ImGui::TextColored(ImVec4(0.45f, 0.75f, 1.0f, 1.0f), "Offres en cours (tour %d) : %d joueurs, %d engages, reste %d sur %d.",
			mercato.turn, static_cast<int>(mercato.pendingBids.size()), committed, mercato.remainingBudget - committed, mercato.remainingBudget);
		ImGui::SetItemTooltip("Lues sur MPG au chargement (colonne 'Ma mise', filtre 'Mes offres'). Rechargez apres les avoir modifiees sur MPG.");
		}

	// Tournoi : prix fixes, contraintes de l'organisateur.
	if (dataSet.tournament)
		{
		ImGui::TextColored(ImVec4(0.45f, 0.75f, 1.0f, 1.0f), "Tournoi : prix fixes, l'effectif propose est le meilleur pour le budget.");
		for (const std::string& constraint : dataSet.tournament->constraints)
			ImGui::BulletText("%s", constraint.c_str());
		ImGui::BulletText("%d joueurs eligibles", static_cast<int>(dataSet.tournament->prices.size()));
		}

	// Le contexte est modifie directement dans le jeu de donnees du moteur ; les valeurs
	// chargees sont gardees a part par le moteur (bouton Restaurer).
	if (!ImGui::CollapsingHeader("Contexte de la ligue et du mercato"))
		return;

	bool edited = false;

	ImGui::TextDisabled("Valeurs lues sur MPG, modifiables (simulation ou correction).");

	edited |= InputContextInt("Coachs", league.coachCount, 2, 20, "Nombre de coachs de la ligue : influence la concurrence au mercato et la duree de la ligue.");
	ImGui::SameLine();
	edited |= InputContextInt("Budget initial", league.budget, 1, 2000, nullptr);
	ImGui::SameLine();
	edited |= InputContextInt("Tour de mercato", mercato.turn, 1, 50, "Le tour influence l'agressivite des mises.");
	ImGui::SameLine();
	edited |= InputContextInt("Budget restant", mercato.remainingBudget, 0, 2000, "Les mises sont plafonnees par ce budget, moins la reserve pour completer l'effectif minimal.");

	edited |= InputContextInt("1re journee", league.firstGameweek, 1, 60, "Premiere journee reelle couverte par la competition MPG.");
	ImGui::SameLine();
	edited |= InputContextInt("Derniere journee", league.lastGameweek, 1, 60, "Derniere journee reelle couverte, playoffs inclus.");
	ImGui::SameLine();
	ImGui::Text("= %d journees (dont %d de playoffs)", league.GameweekCount(), league.playoffGameweeks);

	ImGui::TextUnformatted("Effectif minimal :");
	for (std::size_t position = 0; position < WMPG_POSITION_COUNT; ++position)
		{
		ImGui::SameLine();
		ImGui::PushID(static_cast<int>(position));
		edited |= InputContextInt(WMPGPositionShortName(WMPGPositionFromIndex(position)), league.minimumPlayers[position], 0, 15, nullptr);
		ImGui::PopID();
		}
	ImGui::SameLine();
	edited |= InputContextInt("Effectif max", league.maximumSquadSize, 18, 50,
		"Effectif total maximal, offres du tour comprises. Option de ligue \"Limiter les effectifs\" (sinon 30).");
	if (league.squadRestricted)
		{
		std::string limits;
		for (std::size_t position = 0; position < WMPG_POSITION_COUNT; ++position)
			if (league.maximumPlayers[position] > 0)
				limits += std::string(limits.empty() ? "" : ", ") + WMPGPositionShortName(WMPGPositionFromIndex(position)) + " " + std::to_string(league.maximumPlayers[position]);
		ImGui::SameLine();
		ImGui::TextDisabled("%s", limits.empty() ? "(limite de la ligue)" : ("(limite de la ligue : " + limits + ")").c_str());
		}

	ImGui::Text("Joueurs deja dans l'effectif : %d   -   joueurs pris par d'autres coachs : %d",
		static_cast<int>(mercato.ownedPlayers.size()), static_cast<int>(mercato.unavailablePlayerIds.size()));

	if (ImGui::Button("Restaurer les valeurs chargees"))
		{
		m_state.engine.ResetContextOverrides();
		edited = true;
		}

	ImGui::SameLine();
	ImGui::Checkbox("Forcer le rafraichissement", &m_state.forceRefresh);
	ImGui::SetItemTooltip("Ignore le cache local au prochain chargement.");
	ImGui::SameLine();
	ImGui::Checkbox("Detail match par match", &m_state.loadPlayerDetails);
	ImGui::SetItemTooltip("Une requete par joueur (lent au premier chargement, puis mis en cache) : titularisations et notes recentes plus precises, penaltys.");
	ImGui::SameLine();

	if (ImGui::Button("Recharger") && m_state.competition)
		m_state.StartLoad(*m_state.competition);

	if (!dataSet.warnings.empty())
		{
		const std::string title = "Avertissements (" + std::to_string(dataSet.warnings.size()) + ")###Warnings";

		if (ImGui::TreeNode(title.c_str()))
			{
			for (const std::string& warning : dataSet.warnings)
				ImGui::BulletText("%s", warning.c_str());
			ImGui::TreePop();
			}
		}

	if (edited && m_state.autoRecalculate)
		m_state.Recalculate();
	}

void WMPGMercatoPanel::DrawFilters()
	{
	const char* positions[] = { "Tous les postes", "Gardiens", "Defenseurs", "Milieux", "Attaquants" };

	ImGui::SetNextItemWidth(ImGui::GetFontSize() * 9.0f);
	m_rowsDirty |= ImGui::Combo("##Position", &m_positionFilter, positions, IM_ARRAYSIZE(positions));

	ImGui::SameLine();
	ImGui::SetNextItemWidth(ImGui::GetFontSize() * 12.0f);
	m_rowsDirty |= ImGui::InputTextWithHint("##Search", "Joueur ou club", m_search, sizeof(m_search));

	ImGui::SameLine();
	m_rowsDirty |= ImGui::Checkbox("Disponibles", &m_onlyAvailable);
	ImGui::SetItemTooltip("Masque les joueurs deja achetes par d'autres coachs.");
	ImGui::SameLine();
	m_rowsDirty |= ImGui::Checkbox("Recommandes", &m_onlyRecommended);
	ImGui::SetItemTooltip("Masque les joueurs dont la valeur estimee est inferieure a la cote.");
	ImGui::SameLine();
	m_rowsDirty |= ImGui::Checkbox("Effectif optimal", &m_onlyPlan);

	const WMPGMercatoState& mercato = m_state.engine.GetDataSet().mercato;
	if (!mercato.pendingBids.empty())
		{
		ImGui::SameLine();
		m_rowsDirty |= ImGui::Checkbox("Mes offres", &m_onlyPendingBids);
		ImGui::SetItemTooltip("Seulement les joueurs sur lesquels vous avez une offre en cours sur MPG (quels que soient les filtres Incertains et Surcotes).");
		}

	ImGui::SameLine();
	m_rowsDirty |= ImGui::Checkbox("Incertains", &m_showUncertain);
	ImGui::SetItemTooltip("Affiche les joueurs incertains, blesses, suspendus ou absents (statut MPG ou correction manuelle).\n"
		"Affichage seulement : l'effectif propose les ecarte selon les parametres de l'optimiseur.");

	ImGui::SameLine();
	m_rowsDirty |= ImGui::Checkbox("Surcotes", &m_showOverrated);
	ImGui::SetItemTooltip("Affiche les joueurs commentes 'Surcote' : valeur estimee inferieure a la cote, dans le budget du tour.\n"
		"Decoche, ils sont masques (affichage seulement). 'Recommandes' masque en plus les surcotes hors budget.");

	ImGui::SameLine();
	ImGui::TextDisabled("%d joueurs", static_cast<int>(m_rows.size()));
	}

void WMPGMercatoPanel::RebuildRows()
	{
	const WMPGMercatoEngine& engine = m_state.engine;
	const WMPGMercatoDataSet& dataSet = engine.GetDataSet();
	const auto& evaluations = engine.GetEvaluations();
	const auto& bids = engine.GetBids();
	const auto& available = engine.GetAvailability();

	m_rows.clear();

	if (!engine.HasResults())
		return;

	const std::string search = ToLower(m_search);

	for (std::size_t p = 0; p < dataSet.players.size(); ++p)
		{
		const WMPGPlayerProfile& player = dataSet.players[p];

		if (m_positionFilter > 0 && WMPGPositionIndex(player.position) != static_cast<std::size_t>(m_positionFilter - 1)) continue;
		if (m_onlyPendingBids)
			{
			if (engine.GetPendingBid(p) <= 0) continue;
			}
		else
			{
			if (!m_showOverrated && IsOverrated(bids[p])) continue;
			if (!m_showUncertain && IsUncertain(player)) continue;
			}
		if (m_onlyAvailable && !available[p] && !engine.IsOwned(p)) continue;
		if (m_onlyRecommended && !bids[p].recommended) continue;
		if (m_onlyPlan && !engine.IsInPlan(p)) continue;

		if (!search.empty())
			{
			const std::string haystack = ToLower(player.firstName + " " + player.lastName + " " + dataSet.GetClubName(player.clubId));
			if (haystack.find(search) == std::string::npos) continue;
			}

		m_rows.push_back(p);
		}

	auto key = [&](std::size_t p) -> double
		{
		const WMPGPlayerProfile& player = dataSet.players[p];
		const WMPGPlayerEvaluation& evaluation = evaluations[p];
		const WMPGBidRange& bid = bids[p];

		switch (m_sortColumn)
			{
			case ColumnStatus: return engine.IsOwned(p) ? 3.0 : engine.GetPendingBid(p) > 0 ? 2.0 : engine.IsInPlan(p) ? 1.0 : 0.0;
			case ColumnPendingBid: return engine.GetPendingBid(p);
			case ColumnPosition: return static_cast<double>(WMPGPositionIndex(player.position)) * 100.0 + static_cast<int>(player.ultraPosition);
			case ColumnAvailability: return static_cast<double>(player.availability == WMPGPlayerAvailability::Unknown ? 0 : static_cast<int>(player.availability));
			case ColumnQuotation: return player.quotation;
			case ColumnScore: return evaluation.score;
			case ColumnStart: return evaluation.startProbability;
			case ColumnExpectedGoals: return evaluation.expectedGoals;
			case ColumnRating: return evaluation.expectedRating;
			case ColumnCalendar: return evaluation.calendarFactor;
			case ColumnReliability: return evaluation.reliability;
			case ColumnMinimum: return bid.minimum;
			case ColumnTarget: return bid.target;
			case ColumnMaximum: return bid.maximum;
			case ColumnFairValue: return bid.fairValue;
			case ColumnMarket: return bid.marketEstimate;
			default: return evaluation.score;
			}
		};

	std::stable_sort(m_rows.begin(), m_rows.end(), [&](std::size_t a, std::size_t b)
		{
		if (m_sortColumn == ColumnName || m_sortColumn == ColumnClub || m_sortColumn == ColumnComment)
			{
			const std::string left = m_sortColumn == ColumnName ? dataSet.players[a].lastName : m_sortColumn == ColumnClub ? dataSet.GetClubName(dataSet.players[a].clubId) : bids[a].comment;
			const std::string right = m_sortColumn == ColumnName ? dataSet.players[b].lastName : m_sortColumn == ColumnClub ? dataSet.GetClubName(dataSet.players[b].clubId) : bids[b].comment;
			return m_sortDescending ? left > right : left < right;
			}

		return m_sortDescending ? key(a) > key(b) : key(a) < key(b);
		});

	m_rowsDirty = false;
	m_rowsRunCounter = engine.GetRunCounter();
	}

void WMPGMercatoPanel::DrawPlayerTable()
	{
	const WMPGMercatoEngine& engine = m_state.engine;

	if (!engine.HasResults())
		{
		ImGui::TextUnformatted("Aucun resultat : lancez un calcul.");
		return;
		}

	const ImGuiTableFlags flags =
		ImGuiTableFlags_Sortable | ImGuiTableFlags_RowBg | ImGuiTableFlags_Borders | ImGuiTableFlags_ScrollY | ImGuiTableFlags_ScrollX |
		ImGuiTableFlags_Resizable | ImGuiTableFlags_Reorderable | ImGuiTableFlags_Hideable | ImGuiTableFlags_SizingFixedFit;

	if (!ImGui::BeginTable("##Players", ColumnCount, flags))
		return;

	const ImGuiTableColumnFlags numeric = ImGuiTableColumnFlags_PreferSortDescending;

	ImGui::TableSetupScrollFreeze(2, 1);
	ImGui::TableSetupColumn("", numeric, 0.0f, ColumnStatus);
	ImGui::TableSetupColumn("Joueur", ImGuiTableColumnFlags_NoHide, 0.0f, ColumnName);
	ImGui::TableSetupColumn("Club", 0, 0.0f, ColumnClub);
	ImGui::TableSetupColumn("Poste", 0, 0.0f, ColumnPosition);
	ImGui::TableSetupColumn("Etat", numeric, 0.0f, ColumnAvailability);
	ImGui::TableSetupColumn("Cote", numeric, 0.0f, ColumnQuotation);
	ImGui::TableSetupColumn("Note", numeric | ImGuiTableColumnFlags_DefaultSort, 0.0f, ColumnScore);
	ImGui::TableSetupColumn("Titu.", numeric, 0.0f, ColumnStart);
	ImGui::TableSetupColumn("Buts att.", numeric, 0.0f, ColumnExpectedGoals);
	ImGui::TableSetupColumn("Note MPG", numeric, 0.0f, ColumnRating);
	ImGui::TableSetupColumn("Calend.", numeric, 0.0f, ColumnCalendar);
	ImGui::TableSetupColumn("Fiab.", numeric, 0.0f, ColumnReliability);
	ImGui::TableSetupColumn("Min", numeric, 0.0f, ColumnMinimum);
	ImGui::TableSetupColumn("Cible", numeric, 0.0f, ColumnTarget);
	ImGui::TableSetupColumn("Max", numeric, 0.0f, ColumnMaximum);
	ImGui::TableSetupColumn("Ma mise", numeric, 0.0f, ColumnPendingBid);
	ImGui::TableSetupColumn("Valeur", numeric, 0.0f, ColumnFairValue);
	ImGui::TableSetupColumn("Marche", numeric, 0.0f, ColumnMarket);
	ImGui::TableSetupColumn("Commentaire", 0, 0.0f, ColumnComment);
	ImGui::TableHeadersRow();

	if (ImGuiTableSortSpecs* sortSpecs = ImGui::TableGetSortSpecs())
		{
		if (sortSpecs->SpecsDirty && sortSpecs->SpecsCount > 0)
			{
			m_sortColumn = static_cast<int>(sortSpecs->Specs[0].ColumnUserID);
			m_sortDescending = sortSpecs->Specs[0].SortDirection == ImGuiSortDirection_Descending;
			m_rowsDirty = true;
			sortSpecs->SpecsDirty = false;
			}
		}

	if (m_rowsDirty || m_rowsRunCounter != engine.GetRunCounter())
		RebuildRows();

	const WMPGMercatoDataSet& dataSet = engine.GetDataSet();
	const auto& evaluations = engine.GetEvaluations();
	const auto& bids = engine.GetBids();
	const auto& available = engine.GetAvailability();

	ImGuiListClipper clipper;
	clipper.Begin(static_cast<int>(m_rows.size()));

	while (clipper.Step())
		{
		for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row)
			{
			const std::size_t p = m_rows[row];
			const WMPGPlayerProfile& player = dataSet.players[p];
			const WMPGPlayerEvaluation& evaluation = evaluations[p];
			const WMPGBidRange& bid = bids[p];

			const bool owned = engine.IsOwned(p);
			const bool inPlan = engine.IsInPlan(p);
			const bool unavailable = !available[p] && !owned;
			const int pendingBid = engine.GetPendingBid(p);
			const bool dimmed = unavailable || !bid.affordable;

			ImGui::TableNextRow();
			ImGui::PushID(static_cast<int>(p));

			if (dimmed)
				ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));

			ImGui::TableSetColumnIndex(ColumnStatus);
			if (owned) ImGui::TextColored(ImVec4(0.4f, 0.9f, 0.4f, 1.0f), "Possede");
			else if (pendingBid > 0) ImGui::TextColored(ImVec4(0.45f, 0.75f, 1.0f, 1.0f), inPlan ? "Offre+Cible" : "Offre");
			else if (inPlan) ImGui::TextColored(ImVec4(1.0f, 0.85f, 0.3f, 1.0f), "Cible");
			else if (unavailable) ImGui::TextUnformatted("Pris");

			ImGui::TableSetColumnIndex(ColumnName);
			const bool selected = m_state.selectedPlayer && *m_state.selectedPlayer == p;
			if (ImGui::Selectable(player.GetDisplayName().c_str(), selected, ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap))
				m_state.selectedPlayer = p;

			ImGui::TableSetColumnIndex(ColumnClub);
			ImGui::TextUnformatted(dataSet.GetClubName(player.clubId).c_str());

			ImGui::TableSetColumnIndex(ColumnPosition);
			ImGui::Text("%s (%s)", WMPGPositionShortName(player.position), WMPGUltraPositionShortName(player.ultraPosition));

			ImGui::TableSetColumnIndex(ColumnAvailability);
			switch (player.availability)
				{
				case WMPGPlayerAvailability::Injured:
				case WMPGPlayerAvailability::Absent:
					ImGui::TextColored(ImVec4(1.0f, 0.35f, 0.35f, 1.0f), "%s", WMPGAvailabilityName(player.availability));
					break;
				case WMPGPlayerAvailability::Suspended:
				case WMPGPlayerAvailability::Uncertain:
					ImGui::TextColored(ImVec4(1.0f, 0.7f, 0.3f, 1.0f), "%s", WMPGAvailabilityName(player.availability));
					break;
				default:
					break;
				}

			ImGui::TableSetColumnIndex(ColumnQuotation);
			ImGui::Text("%d", player.quotation);

			ImGui::TableSetColumnIndex(ColumnScore);
			ImGui::Text("%.1f", evaluation.score);

			ImGui::TableSetColumnIndex(ColumnStart);
			ImGui::Text("%.0f%%", evaluation.startProbability * 100.0);

			ImGui::TableSetColumnIndex(ColumnExpectedGoals);
			ImGui::Text("%.1f", evaluation.expectedGoals);

			ImGui::TableSetColumnIndex(ColumnRating);
			if (evaluation.expectedRating > 0.0) ImGui::Text("%.2f", evaluation.expectedRating);
			else ImGui::TextDisabled("-");

			ImGui::TableSetColumnIndex(ColumnCalendar);
			ImGui::Text("%.2f", evaluation.calendarFactor);

			ImGui::TableSetColumnIndex(ColumnReliability);
			ImGui::Text("%.0f%%", evaluation.reliability * 100.0);

			ImGui::TableSetColumnIndex(ColumnMinimum);
			ImGui::Text("%d", bid.minimum);

			ImGui::TableSetColumnIndex(ColumnTarget);
			ImGui::Text("%d", bid.target);

			ImGui::TableSetColumnIndex(ColumnMaximum);
			ImGui::Text("%d", bid.maximum);

			// Notre offre en cours, situee par rapport a la fourchette calculee.
			ImGui::TableSetColumnIndex(ColumnPendingBid);
			if (pendingBid > 0)
				{
				if (pendingBid > bid.maximum)
					{
					ImGui::TextColored(ImVec4(1.0f, 0.6f, 0.3f, 1.0f), "%d", pendingBid);
					ImGui::SetItemTooltip("%d au-dessus du max calcule (%d).", pendingBid - bid.maximum, bid.maximum);
					}
				else if (pendingBid < bid.minimum)
					{
					ImGui::TextColored(ImVec4(0.6f, 0.75f, 1.0f, 1.0f), "%d", pendingBid);
					ImGui::SetItemTooltip("%d sous le min calcule (%d) : risque de perdre le joueur.", bid.minimum - pendingBid, bid.minimum);
					}
				else
					{
					ImGui::TextColored(ImVec4(0.4f, 0.9f, 0.4f, 1.0f), "%d", pendingBid);
					ImGui::SetItemTooltip("Dans la fourchette calculee (%d - %d, cible %d).", bid.minimum, bid.maximum, bid.target);
					}
				}

			ImGui::TableSetColumnIndex(ColumnFairValue);
			ImGui::Text("%.0f", bid.fairValue);

			ImGui::TableSetColumnIndex(ColumnMarket);
			ImGui::Text("%.0f", bid.marketEstimate);

			ImGui::TableSetColumnIndex(ColumnComment);
			ImGui::TextUnformatted(bid.comment.c_str());

			if (dimmed)
				ImGui::PopStyleColor();

			ImGui::PopID();
			}
		}

	ImGui::EndTable();
	}
