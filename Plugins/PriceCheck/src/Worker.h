// A thread that runs jobs one after the other. Destroying it cancels its web requests (they wait on
// Stop()) and drops the jobs still waiting: declare it after everything its jobs use.
#pragma once

#include <Windows.h>

#include <deque>
#include <exception>
#include <functional>
#include <mutex>
#include <thread>
#include <utility>

class Worker {
public:
    Worker() { m_thread = std::thread([this] { Run(); }); }
    ~Worker() {
        SetEvent(m_stop);
        m_thread.join();
        CloseHandle(m_wake);
        CloseHandle(m_stop);
    }
    Worker(const Worker&) = delete;
    Worker& operator=(const Worker&) = delete;

    void Post(std::function<void()> job) {
        {
            std::lock_guard lock(m_mutex);
            m_jobs.push_back(std::move(job));
        }
        SetEvent(m_wake);
    }

    HANDLE Stop() const { return m_stop; }
    // Between two attempts; false when stopping.
    bool Sleep(DWORD milliseconds) const { return WaitForSingleObject(m_stop, milliseconds) == WAIT_TIMEOUT; }

private:
    void Run() {
        const HANDLE handles[] = { m_stop, m_wake };
        while (WaitForMultipleObjects(2, handles, FALSE, INFINITE) == WAIT_OBJECT_0 + 1) {
            while (WaitForSingleObject(m_stop, 0) == WAIT_TIMEOUT) {
                std::function<void()> job;
                {
                    std::lock_guard lock(m_mutex);
                    if (m_jobs.empty()) break;
                    job = std::move(m_jobs.front());
                    m_jobs.pop_front();
                }
                // An exception must not leave the thread: it would end the host program.
                try { job(); } catch (const std::exception&) {}
            }
        }
    }

    HANDLE m_stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    HANDLE m_wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    std::mutex m_mutex;
    std::deque<std::function<void()>> m_jobs;
    std::thread m_thread;
};
