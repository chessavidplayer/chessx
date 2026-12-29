#include "patternsearch.h"
#include "database.h"
#include "duckdbdatabase.h"
#include "gamex.h"
#include "tags.h"

using namespace chessx;

namespace
{
char pieceToFenChar(Piece p)
{
    switch (p)
    {
    case WhiteKing:   return 'K';
    case WhiteQueen:  return 'Q';
    case WhiteRook:   return 'R';
    case WhiteBishop: return 'B';
    case WhiteKnight: return 'N';
    case WhitePawn:   return 'P';
    case BlackKing:   return 'k';
    case BlackQueen:  return 'q';
    case BlackRook:   return 'r';
    case BlackBishop: return 'b';
    case BlackKnight: return 'n';
    case BlackPawn:   return 'p';
    default:          return 0;
    }
}
} // namespace

QString PatternQuery::toSubFen() const
{
    QStringList ranks;
    for (int rank = 7; rank >= 0; --rank)
    {
        QString rStr;
        int emptyRun = 0;
        for (int file = 0; file < 8; ++file)
        {
            int sq = rank * 8 + file;
            char ch = pieceToFenChar(board[sq]);
            if (ch != 0)
            {
                if (emptyRun > 0)
                {
                    rStr.append(QString::number(emptyRun));
                    emptyRun = 0;
                }
                rStr.append(QLatin1Char(ch));
            }
            else
            {
                ++emptyRun;
            }
        }
        if (emptyRun > 0)
        {
            rStr.append(QString::number(emptyRun));
        }
        ranks.append(rStr);
    }
    return ranks.join(QLatin1Char('/'));
}

PatternSearch::PatternSearch(Database* db, const PatternQuery& query)
    : Search(db), m_query(query)
{
}

void PatternSearch::Prepare(volatile bool& breakFlag)
{
    m_useDuckDbCache = false;
    m_duckDbMatches.clear();

    if (auto* ddb = qobject_cast<DuckDbDatabase*>(m_database))
    {
        m_duckDbMatches = ddb->searchPattern(m_query, breakFlag);
        m_useDuckDbCache = true;
    }
}
int PatternSearch::matches(GameId index) const
{
    if (!m_database) return 0;
    if (m_useDuckDbCache) return m_duckDbMatches.contains(index) ? 1 : 0;
    if (!matchesHeaders(index)) return 0;
    if (!m_query.hasBoardPattern() && !m_query.hasMaterialFilter() && m_query.sideToMove == 0) return 1;

    GameX g;
    if (!m_database->loadGame(index, g)) return 0;
    g.moveToStart();
    for (int ply = 0; ; ++ply)
    {
        int moveNum = (ply / 2) + 1;
        if (moveNum >= m_query.minMove && moveNum <= m_query.maxMove)
        {
            const BoardX& b = g.board();
            bool sideOk = (m_query.sideToMove == 0) ||
                          (m_query.sideToMove == 1 && b.toMove() == White) ||
                          (m_query.sideToMove == 2 && b.toMove() == Black);
            if (sideOk && matchesBoard(b) && matchesMaterial(b)) return 1;
        }
        if (moveNum > m_query.maxMove || !g.forward()) break;
    }
    return 0;
}
bool PatternSearch::matchesHeaders(GameId index) const
{
    QString w = m_database->tagValue(index, TagNameWhite);
    QString b = m_database->tagValue(index, TagNameBlack);

    if (!m_query.whiteName.isEmpty() || !m_query.blackName.isEmpty())
    {
        bool direct = (m_query.whiteName.isEmpty() || w.contains(m_query.whiteName, Qt::CaseInsensitive)) &&
                      (m_query.blackName.isEmpty() || b.contains(m_query.blackName, Qt::CaseInsensitive));
        bool swapped = m_query.ignoreColors &&
                       (m_query.whiteName.isEmpty() || b.contains(m_query.whiteName, Qt::CaseInsensitive)) &&
                       (m_query.blackName.isEmpty() || w.contains(m_query.blackName, Qt::CaseInsensitive));
        if (!direct && !swapped) return false;
    }

    if (!m_query.eventName.isEmpty() &&
        !m_database->tagValue(index, TagNameEvent).contains(m_query.eventName, Qt::CaseInsensitive))
        return false;

    if (!m_query.ecoFrom.isEmpty() || !m_query.ecoTo.isEmpty())
    {
        QString eco = m_database->tagValue(index, TagNameECO).trimmed().toUpper();
        if (!m_query.ecoFrom.isEmpty() && eco < m_query.ecoFrom.trimmed().toUpper()) return false;
        if (!m_query.ecoTo.isEmpty() && eco > m_query.ecoTo.trimmed().toUpper()) return false;
    }

        if (m_query.minWhiteElo > 0 || m_query.maxWhiteElo > 0 || m_query.minBlackElo > 0 || m_query.maxBlackElo > 0)
    {
        auto parseElo = [](const QString& raw) -> int {
            QString digits;
            for (QChar ch : raw) { if (ch.isDigit()) digits.append(ch); }
            return digits.toInt();
        };
        int wElo = parseElo(m_database->tagValue(index, TagNameWhiteElo));
        int bElo = parseElo(m_database->tagValue(index, TagNameBlackElo));
        if (m_query.minWhiteElo > 0 && wElo < m_query.minWhiteElo) return false;
        if (m_query.maxWhiteElo > 0 && (wElo <= 0 || wElo > m_query.maxWhiteElo)) return false;
        if (m_query.minBlackElo > 0 && bElo < m_query.minBlackElo) return false;
        if (m_query.maxBlackElo > 0 && (bElo <= 0 || bElo > m_query.maxBlackElo)) return false;
    }

    if (m_query.minYear > 0 || m_query.maxYear > 0)
    {
        int yr = m_database->tagValue(index, TagNameDate).left(4).toInt();
        if (m_query.minYear > 0 && yr < m_query.minYear) return false;
        if (m_query.maxYear > 0 && yr > m_query.maxYear) return false;
    }

    QString res = m_database->tagValue(index, TagNameResult).trimmed();
    if (res == QStringLiteral("1-0")) return m_query.resWhiteWin;
    if (res == QStringLiteral("1/2-1/2")) return m_query.resDraw;
    if (res == QStringLiteral("0-1")) return m_query.resBlackWin;
    return m_query.resOther;
}

bool PatternSearch::matchesBoard(const BoardX& b) const
{
    for (int sq = 0; sq < 64; ++sq)
    {
        Piece actual = b.pieceAt(static_cast<Square>(sq));
        if ((m_query.board[sq] != Empty && actual != m_query.board[sq]) ||
            (m_query.mustBeEmpty[sq] && actual != Empty))
            return false;
    }
    return true;
}
bool PatternSearch::matchesMaterial(const BoardX& b) const
{
    if (!m_query.hasMaterialFilter()) return true;
    int wc[6] = {0}, bc[6] = {0}, wL = 0, wD = 0, bL = 0, bD = 0;
    for (int s = 0; s < 64; ++s)
    {
        Piece p = b.pieceAt(static_cast<Square>(s));
        bool light = ((s / 8) + (s % 8)) % 2 != 0;
        if (p >= WhiteKing && p <= WhitePawn) { wc[p - WhiteKing]++; if (p == WhiteBishop) (light ? wL++ : wD++); }
        else if (p >= BlackKing && p <= BlackPawn) { bc[p - BlackKing]++; if (p == BlackBishop) (light ? bL++ : bD++); }
    }
    for (int i = 0; i < 6; ++i)
        if ((m_query.minWhite[i] >= 0 && wc[i] < m_query.minWhite[i]) || (m_query.maxWhite[i] >= 0 && wc[i] > m_query.maxWhite[i]) ||
            (m_query.minBlack[i] >= 0 && bc[i] < m_query.minBlack[i]) || (m_query.maxBlack[i] >= 0 && bc[i] > m_query.maxBlack[i]))
            return false;
    return !m_query.oppositeColoredBishops || (wL > 0 && !wD && bD > 0 && !bL) || (wD > 0 && !wL && bL > 0 && !bD);
}
