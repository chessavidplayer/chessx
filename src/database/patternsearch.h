#ifndef PATTERNSEARCH_H_INCLUDED
#define PATTERNSEARCH_H_INCLUDED

#include "board.h"
#include "search.h"
#include <QSet>
#include <QString>

struct PatternQuery
{
    // Partial board: Empty = wildcard (don't care), WhiteKing..BlackPawn = required piece
    Piece board[64];
    bool mustBeEmpty[64];

    // Position constraints
    int sideToMove = 0; // 0 = Any, 1 = White, 2 = Black
    int minMove = 1;
    int maxMove = 999;

    // Material counts (-1 = any)
    int minWhite[6] = {-1, -1, -1, -1, -1, -1}; // K, Q, R, B, N, P
    int maxWhite[6] = {-1, -1, -1, -1, -1, -1};
    int minBlack[6] = {-1, -1, -1, -1, -1, -1};
    int maxBlack[6] = {-1, -1, -1, -1, -1, -1};
    bool oppositeColoredBishops = false;

    // Header filters
    QString whiteName;
    QString blackName;
    bool ignoreColors = false;
    QString eventName;
    QString ecoFrom;
    QString ecoTo;
    int minWhiteElo = 0;
    int maxWhiteElo = 0;
    int minBlackElo = 0;
    int maxBlackElo = 0;
    int minYear = 0;
    int maxYear = 0;
    bool resWhiteWin = true;
    bool resDraw = true;
    bool resBlackWin = true;
    bool resOther = true;

    PatternQuery()
    {
        for (int i = 0; i < 64; ++i)
        {
            board[i] = Empty;
            mustBeEmpty[i] = false;
        }
    }

    bool hasBoardPattern() const
    {
        for (int i = 0; i < 64; ++i)
        {
            if (board[i] != Empty || mustBeEmpty[i])
            {
                return true;
            }
        }
        return false;
    }

    bool hasMaterialFilter() const
    {
        if (oppositeColoredBishops) return true;
        for (int i = 0; i < 6; ++i)
        {
            if (minWhite[i] >= 0 || maxWhite[i] >= 0 || minBlack[i] >= 0 || maxBlack[i] >= 0)
            {
                return true;
            }
        }
        return false;
    }

    QString toSubFen() const;
};

class PatternSearch : public Search
{
    Q_OBJECT
public:
    PatternSearch(Database* db, const PatternQuery& query);
    void Prepare(volatile bool& breakFlag) override;
    int matches(GameId index) const override;

private:
    bool matchesHeaders(GameId index) const;
    bool matchesBoard(const BoardX& b) const;
    bool matchesMaterial(const BoardX& b) const;

    PatternQuery m_query;
    bool m_useDuckDbCache = false;
    QSet<GameId> m_duckDbMatches;
};

#endif // PATTERNSEARCH_H_INCLUDED
