#include "WMPGParameterEditor.h"

#include "WMPGParameters.h"

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

namespace
	{
	// Widget d'un parametre. Renvoie true en fin de saisie.
	bool DrawParameterWidget(WMPGParameterSet& parameters, WMPGParameter& parameter, const char* label, float width)
		{
		bool completed = false;

		ImGui::PushID(parameter.id.c_str());

		if (width > 0.0f)
			ImGui::SetNextItemWidth(width);

		switch (parameter.type)
			{
			case WMPGParameterType::Bool:
				{
				bool value = parameter.value >= 0.5;
				if (ImGui::Checkbox(label, &value))
					{
					parameters.Set(parameter.id, value ? 1.0 : 0.0);
					completed = true;
					}
				break;
				}

			case WMPGParameterType::Int:
				{
				int value = static_cast<int>(std::lround(parameter.value));
				if (ImGui::SliderInt(label, &value, static_cast<int>(parameter.minimum), static_cast<int>(parameter.maximum), "%d", ImGuiSliderFlags_AlwaysClamp))
					parameters.Set(parameter.id, value);
				completed = ImGui::IsItemDeactivatedAfterEdit();
				break;
				}

			case WMPGParameterType::Float:
				{
				float value = static_cast<float>(parameter.value);
				const char* format = parameter.maximum - parameter.minimum <= 2.0 ? "%.3f" : "%.2f";

				if (ImGui::SliderFloat(label, &value, static_cast<float>(parameter.minimum), static_cast<float>(parameter.maximum), format, ImGuiSliderFlags_AlwaysClamp))
					parameters.Set(parameter.id, value);
				completed = ImGui::IsItemDeactivatedAfterEdit();
				break;
				}
			}

		if (ImGui::BeginItemTooltip())
			{
			ImGui::PushTextWrapPos(ImGui::GetFontSize() * 30.0f);
			if (!parameter.description.empty()) ImGui::TextUnformatted(parameter.description.c_str());
			ImGui::TextDisabled("Defaut : %g  (Ctrl+clic pour saisir une valeur)", parameter.defaultValue);
			ImGui::PopTextWrapPos();
			ImGui::EndTooltip();
			}

		// Double-clic droit : retour a la valeur par defaut.
		if (ImGui::IsItemClicked(ImGuiMouseButton_Right) && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Right))
			{
			parameters.Set(parameter.id, parameter.defaultValue);
			completed = true;
			}

		ImGui::PopID();

		return completed;
		}

	bool DrawTableGroup(WMPGParameterSet& parameters, const std::vector<WMPGParameter*>& group)
		{
		std::vector<std::string> rows;
		std::vector<std::string> columns;

		for (const WMPGParameter* parameter : group)
			{
			if (std::find(rows.begin(), rows.end(), parameter->rowLabel) == rows.end()) rows.push_back(parameter->rowLabel);
			if (std::find(columns.begin(), columns.end(), parameter->columnLabel) == columns.end()) columns.push_back(parameter->columnLabel);
			}

		bool completed = false;

		const ImGuiTableFlags flags = ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp;

		if (ImGui::BeginTable("##ParameterTable", static_cast<int>(columns.size()) + 1, flags))
			{
			ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthStretch, 2.0f);
			for (const std::string& column : columns)
				ImGui::TableSetupColumn(column.c_str(), ImGuiTableColumnFlags_WidthStretch, 1.0f);
			ImGui::TableHeadersRow();

			for (const std::string& row : rows)
				{
				ImGui::TableNextRow();
				ImGui::TableSetColumnIndex(0);
				ImGui::TextUnformatted(row.c_str());

				for (std::size_t c = 0; c < columns.size(); ++c)
					{
					ImGui::TableSetColumnIndex(static_cast<int>(c) + 1);

					for (WMPGParameter* parameter : group)
						if (parameter->rowLabel == row && parameter->columnLabel == columns[c])
							completed |= DrawParameterWidget(parameters, *parameter, "##value", -FLT_MIN);
					}
				}

			ImGui::EndTable();
			}

		return completed;
		}
	}

bool WMPGDrawParameterSet(WMPGParameterSet& parameters)
	{
	// Groupes dans l'ordre de declaration.
	std::vector<std::string> groupNames;
	for (const WMPGParameter& parameter : parameters.GetParameters())
		if (std::find(groupNames.begin(), groupNames.end(), parameter.group) == groupNames.end())
			groupNames.push_back(parameter.group);

	bool completed = false;

	for (const std::string& groupName : groupNames)
		{
		std::vector<WMPGParameter*> group;
		for (WMPGParameter& parameter : parameters.GetParameters())
			if (parameter.group == groupName)
				group.push_back(&parameter);

		ImGui::PushID(groupName.c_str());

		const char* title = groupName.empty() ? "General" : groupName.c_str();

		if (ImGui::CollapsingHeader(title, ImGuiTreeNodeFlags_DefaultOpen))
			{
			const bool isTable = std::all_of(group.begin(), group.end(), [](const WMPGParameter* parameter)
				{
				return !parameter->rowLabel.empty() && !parameter->columnLabel.empty();
				});

			if (isTable)
				completed |= DrawTableGroup(parameters, group);
			else
				{
				const float width = ImGui::GetContentRegionAvail().x * 0.45f;

				for (WMPGParameter* parameter : group)
					completed |= DrawParameterWidget(parameters, *parameter, parameter->label.c_str(), width);
				}

			ImGui::Spacing();
			}

		ImGui::PopID();
		}

	return completed;
	}
