/****************************************************************************
*   Copyright (C) 2014 by Jens Nissen jens-chessx@gmx.net                   *
****************************************************************************/

#include <QMutex>
#include <QMutexLocker>

#include "ctgdatabase.h"
#include "database.h"
#include "duckdbdatabase.h"
#include "lichessopeningdatabase.h"
#include "openingtreethread.h"
#include "polyglotdatabase.h"

using namespace chessx;

#if defined(_MSC_VER) && defined(_DEBUG)
#define DEBUG_NEW new( _NORMAL_BLOCK, __FILE__, __LINE__ )
#define new DEBUG_NEW
#endif // _MSC_VER

OpeningTreeThread::OpeningTreeThread()
{
    m_games = nullptr;
    m_break = false;
    m_updateFilter = false;
    m_sourceIsDatabase = false;
    m_bEnd = false;
}

void OpeningTreeThread::run()
{
    QMap<Move, MoveData> moves;
    unsigned int games = 0;
    emit progress(0);
    QList<MoveData> emptyMoveList;
    emit MoveUpdate(&m_board, emptyMoveList);
    Database* db = m_filter ? m_filter->database() : nullptr;
    if (auto* ddb = qobject_cast<DuckDbDatabase*>(db))
    {
        games = ddb->getMoveMapForBoard(m_board, moves);
        ProgressUpdate(moves, games, 100, 100);
        if (m_updateFilter && m_filter)
{
    int total = m_filter->size();
    for (int gid = 0; gid < total && !m_break; ++gid)
    {
        int newVal = ddb->findPosition(gid, m_board) + 1;
        if (m_filter->gamePosition(gid) != newVal)
        {
            m_filter->set(gid, newVal);
        }
    }
            if (!m_break && total > 0)
        {
            emit requestGameFilterUpdate(0, m_filter->gamePosition(0));
        }
    }
}

      else if (auto* pgdb = qobject_cast<PolyglotDatabase*>(db))
    {
        games = pgdb->getMoveMapForBoard(m_board, moves);
        ProgressUpdate(moves, games, 100, 100);
    }
    else if (auto* cdb = qobject_cast<CtgDatabase*>(db))
    {
        games = cdb->getMoveMapForBoard(m_board, moves);
        ProgressUpdate(moves, games, 100, 100);
    }
    else if (auto* ldb = qobject_cast<LichessOpeningDatabase*>(db))
    {
        games = ldb->getMoveMapForBoard(m_board, moves);
        ProgressUpdate(moves, games, 100, 100);
    }
    else if (m_filter && db)
    {
        const int batch = 100;
        QList<GameId> rq;
        QList<MoveId> rs;
        auto opts = m_bEnd ? Database::PositionSearch_GameEnd : Database::PositionSearch_Default;
        int total = m_filter->size();
        for (int p = 0; p < total && !m_break; )
        {
            rq.clear();
            rs.clear();
            for (; p < total && rq.size() < batch; ++p)
            {
                if (m_sourceIsDatabase || m_filter->contains(p))
                    rq.append(p);
            }
            db->findPosition(m_board, opts, rq, rs, moves);
            for (auto r : std::as_const(rs))
                if (r != NO_MOVE) ++games;
            ProgressUpdate(moves, games, p, total);
            if (m_updateFilter)
            {
                for (int i = 0; i < rq.size(); ++i)
                    emit requestGameFilterUpdate(rq.at(i), rs.at(i) + 1);
            }
        }
    }
    *m_games = games;
    if (!m_break)
    {
        QList<MoveData> list;
        for (const auto& item : std::as_const(moves))
            list.append(item);
        emit MoveUpdate(&m_board, list);
        emit UpdateFinished(&m_board);
    }
    else
    {
        emit UpdateTerminated(&m_board);
    }
}
void OpeningTreeThread::cancel()
{
    m_break = true;
}

bool OpeningTreeThread::updateFilter(FilterX& filter, const BoardX& board, unsigned int& count, bool upd, bool isDb, bool endPos)
{
    m_break = false;
    m_filter = &filter;
    m_board = board;
    m_games = &count;
    m_bEnd = endPos;
    m_updateFilter = upd;
    m_sourceIsDatabase = isDb;
    start();
    return true;
}

void OpeningTreeThread::ProgressUpdate(QMap<Move, MoveData>& moves, unsigned int count, int cur, int total)
{
    emit progress(total > 0 ? cur * 100 / total : 100);
    if (!m_break)
    {
        *m_games = count;
        QList<MoveData> list;
        for (const auto& item : std::as_const(moves))
            list.append(item);
        emit MoveUpdate(&m_board, list);
    }
}

