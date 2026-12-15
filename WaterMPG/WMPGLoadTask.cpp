#include "WMPGLoadTask.h"

#include <exception>

WMPGLoadTask::~WMPGLoadTask()
	{
	Cancel();
	Join();
	}

void WMPGLoadTask::Join()
	{
	if (m_thread.joinable())
		m_thread.join();
	}

void WMPGLoadTask::Start(Job job)
	{
	if (m_running)
		return;

	Join();

	{
	std::lock_guard lock(m_mutex);
	m_step = "Demarrage";
	m_progress = 0.0f;
	m_result.reset();
	m_error.reset();
	}

	m_cancelRequested = false;
	m_running = true;

	m_thread = std::thread([this, job = std::move(job)]()
		{
		auto progress = [this](const std::string& step, float value)
			{
			std::lock_guard lock(m_mutex);
			m_step = step;
			m_progress = value;
			};

		try
			{
			WMPGMercatoDataSet dataSet = job(progress, m_cancelRequested);

			std::lock_guard lock(m_mutex);
			m_result = std::move(dataSet);
			}
		catch (const std::exception& exception)
			{
			std::lock_guard lock(m_mutex);
			m_error = exception.what();
			}
		catch (...)
			{
			std::lock_guard lock(m_mutex);
			m_error = "Erreur inconnue pendant le chargement.";
			}

		m_running = false;
		});
	}

std::optional<WMPGMercatoDataSet> WMPGLoadTask::TakeResult()
	{
	std::lock_guard lock(m_mutex);

	std::optional<WMPGMercatoDataSet> result = std::move(m_result);
	m_result.reset();
	return result;
	}

std::optional<std::string> WMPGLoadTask::TakeError()
	{
	std::lock_guard lock(m_mutex);

	std::optional<std::string> error = std::move(m_error);
	m_error.reset();
	return error;
	}

void WMPGLoadTask::GetProgress(std::string& step, float& progress) const
	{
	std::lock_guard lock(m_mutex);
	step = m_step;
	progress = m_progress;
	}
