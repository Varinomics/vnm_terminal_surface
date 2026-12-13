#pragma once

#include <QSemaphore>
#include <QThreadPool>

namespace vnm_terminal::test_helpers {

class Search_worker_barrier
{
public:
    Search_worker_barrier()

    :
        m_pool(QThreadPool::globalInstance()),
        m_previous_width(m_pool->maxThreadCount())
    {
        m_pool->setMaxThreadCount(1);
        m_pool->start([
                this
            ]()
            {
                m_started.release();
                m_release.acquire();
                m_finished.release();
            });
    }

    ~Search_worker_barrier()
    {
        release();
        m_finished.acquire();
        m_pool->setMaxThreadCount(m_previous_width);
    }

    bool started() { return m_started.tryAcquire(1, 5000); }

    void release()
    {
        if (!m_released) {
            m_released = true;
            m_release.release();
        }
    }

private:
    QThreadPool* m_pool;
    int          m_previous_width;
    QSemaphore   m_started;
    QSemaphore   m_release;
    QSemaphore   m_finished;
    bool         m_released = false;
};

}
