#include "WMPGParameters.h"

#include "WMPGJsonWriter.h"

#include <WUJson.h>

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <utility>

WMPGParameter& WMPGParameterSet::AddFloat(const std::string& id, const std::string& label, double defaultValue, double minimum, double maximum, const std::string& description)
	{
	WMPGParameter parameter;
	parameter.id = id;
	parameter.label = label;
	parameter.description = description;
	parameter.type = WMPGParameterType::Float;
	parameter.value = defaultValue;
	parameter.defaultValue = defaultValue;
	parameter.minimum = minimum;
	parameter.maximum = maximum;

	return Add(std::move(parameter));
	}

WMPGParameter& WMPGParameterSet::AddInt(const std::string& id, const std::string& label, int defaultValue, int minimum, int maximum, const std::string& description)
	{
	WMPGParameter& parameter = AddFloat(id, label, defaultValue, minimum, maximum, description);
	parameter.type = WMPGParameterType::Int;
	return parameter;
	}

WMPGParameter& WMPGParameterSet::AddBool(const std::string& id, const std::string& label, bool defaultValue, const std::string& description)
	{
	WMPGParameter& parameter = AddFloat(id, label, defaultValue ? 1.0 : 0.0, 0.0, 1.0, description);
	parameter.type = WMPGParameterType::Bool;
	return parameter;
	}

WMPGParameter& WMPGParameterSet::Add(WMPGParameter parameter)
	{
	if (m_index.contains(parameter.id))
		throw std::logic_error("WMPGParameterSet: parametre en double: " + parameter.id);

	parameter.group = m_currentGroup;

	m_index[parameter.id] = m_parameters.size();
	m_parameters.push_back(std::move(parameter));

	return m_parameters.back();
	}

const WMPGParameter* WMPGParameterSet::Find(const std::string& id) const
	{
	const auto iterator = m_index.find(id);
	return iterator != m_index.end() ? &m_parameters[iterator->second] : nullptr;
	}

bool WMPGParameterSet::Contains(const std::string& id) const
	{
	return Find(id) != nullptr;
	}

double WMPGParameterSet::Get(const std::string& id) const
	{
	const WMPGParameter* parameter = Find(id);

	if (parameter == nullptr)
		throw std::logic_error("WMPGParameterSet: parametre inconnu: " + id);

	return parameter->value;
	}

int WMPGParameterSet::GetInt(const std::string& id) const
	{
	return static_cast<int>(std::lround(Get(id)));
	}

bool WMPGParameterSet::GetBool(const std::string& id) const
	{
	return Get(id) >= 0.5;
	}

void WMPGParameterSet::Set(const std::string& id, double value)
	{
	const auto iterator = m_index.find(id);

	if (iterator == m_index.end())
		return;

	WMPGParameter& parameter = m_parameters[iterator->second];

	if (parameter.type == WMPGParameterType::Int || parameter.type == WMPGParameterType::Bool)
		value = std::round(value);

	parameter.value = std::clamp(value, parameter.minimum, parameter.maximum);
	}

void WMPGParameterSet::ResetToDefaults()
	{
	for (WMPGParameter& parameter : m_parameters)
		parameter.value = parameter.defaultValue;
	}

void WMPGParameterSet::WriteJson(WMPGJsonWriter& writer) const
	{
	writer.BeginObject();

	for (const WMPGParameter& parameter : m_parameters)
		{
		writer.Key(parameter.id);

		switch (parameter.type)
			{
			case WMPGParameterType::Float: writer.Number(parameter.value); break;
			case WMPGParameterType::Int: writer.Integer(std::lround(parameter.value)); break;
			case WMPGParameterType::Bool: writer.Bool(parameter.value >= 0.5); break;
			}
		}

	writer.EndObject();
	}

void WMPGParameterSet::ReadJson(const Water::WUJson& json)
	{
	if (!json.IsObject())
		return;

	// Les parametres absents du fichier (nouveaux parametres) gardent leur valeur
	// par defaut ; les parametres inconnus (anciens parametres) sont ignores.
	for (WMPGParameter& parameter : m_parameters)
		{
		if (!json.Contains(parameter.id))
			continue;

		const Water::WUJson value = json.Get(parameter.id);

		if (value.IsBool())
			Set(parameter.id, value.GetBool() ? 1.0 : 0.0);
		else if (value.IsNumber())
			Set(parameter.id, value.GetNumber());
		}
	}
