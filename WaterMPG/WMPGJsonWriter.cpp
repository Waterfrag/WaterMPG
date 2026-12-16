#include "WMPGJsonWriter.h"

#include <cmath>
#include <cstdio>

WMPGJsonWriter& WMPGJsonWriter::BeginObject()
	{
	BeforeValue();
	m_output += '{';
	m_scopes.push_back({ true, true });
	return *this;
	}

WMPGJsonWriter& WMPGJsonWriter::EndObject()
	{
	const bool empty = m_scopes.back().empty;
	m_scopes.pop_back();

	if (!empty) NewLine();
	m_output += '}';
	return *this;
	}

WMPGJsonWriter& WMPGJsonWriter::BeginArray()
	{
	BeforeValue();
	m_output += '[';
	m_scopes.push_back({ false, true });
	return *this;
	}

WMPGJsonWriter& WMPGJsonWriter::EndArray()
	{
	const bool empty = m_scopes.back().empty;
	m_scopes.pop_back();

	if (!empty) NewLine();
	m_output += ']';
	return *this;
	}

WMPGJsonWriter& WMPGJsonWriter::Key(const std::string& key)
	{
	Scope& scope = m_scopes.back();

	if (!scope.empty) m_output += ',';
	scope.empty = false;

	NewLine();
	m_output += '"' + Escape(key) + "\":";
	if (m_pretty) m_output += ' ';

	m_pendingKey = true;
	return *this;
	}

WMPGJsonWriter& WMPGJsonWriter::String(const std::string& value)
	{
	BeforeValue();
	m_output += '"' + Escape(value) + '"';
	return *this;
	}

WMPGJsonWriter& WMPGJsonWriter::Number(double value)
	{
	BeforeValue();

	if (!std::isfinite(value))
		{
		m_output += "null";
		return *this;
		}

	// 10 chiffres significatifs : assez pour les parametres, sans bruit d'arrondi binaire.
	char buffer[64];
	std::snprintf(buffer, sizeof(buffer), "%.10g", value);
	m_output += buffer;
	return *this;
	}

WMPGJsonWriter& WMPGJsonWriter::Integer(int64_t value)
	{
	BeforeValue();
	m_output += std::to_string(value);
	return *this;
	}

WMPGJsonWriter& WMPGJsonWriter::Bool(bool value)
	{
	BeforeValue();
	m_output += value ? "true" : "false";
	return *this;
	}

WMPGJsonWriter& WMPGJsonWriter::Null()
	{
	BeforeValue();
	m_output += "null";
	return *this;
	}

std::string WMPGJsonWriter::Escape(const std::string& value)
	{
	std::string result;
	result.reserve(value.size());

	for (const char character : value)
		{
		switch (character)
			{
			case '"': result += "\\\""; break;
			case '\\': result += "\\\\"; break;
			case '\n': result += "\\n"; break;
			case '\r': result += "\\r"; break;
			case '\t': result += "\\t"; break;
			default:
				if (static_cast<unsigned char>(character) < 0x20)
					{
					char buffer[8];
					std::snprintf(buffer, sizeof(buffer), "\\u%04x", static_cast<unsigned char>(character));
					result += buffer;
					}
				else
					result += character;
			}
		}

	return result;
	}

// Separateur avant une valeur : rien juste apres une cle (Key a deja ecrit la virgule), sinon virgule
// si le tableau courant n'est pas vide, puis retour a la ligne indente.
void WMPGJsonWriter::BeforeValue()
	{
	if (m_pendingKey)
		{
		m_pendingKey = false;
		return;
		}

	if (m_scopes.empty())
		return;

	Scope& scope = m_scopes.back();

	if (!scope.empty) m_output += ',';
	scope.empty = false;

	NewLine();
	}

void WMPGJsonWriter::NewLine()
	{
	if (!m_pretty) return;

	m_output += '\n';
	m_output.append(m_scopes.size() * 2, ' ');
	}
