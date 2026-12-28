QSet<GameId> DuckDbDatabase::searchPattern(const PatternQuery& query, volatile bool& breakFlag)
{
    QSet<GameId> results;
    QStringList whereClauses;

    if (!query.whiteName.isEmpty() || !query.blackName.isEmpty())
    {
        QString wEsc = sqlLiteral(QStringLiteral("%") + query.whiteName + QStringLiteral("%"));
        QString bEsc = sqlLiteral(QStringLiteral("%") + query.blackName + QStringLiteral("%"));
        QString direct = QStringLiteral("(white ILIKE %1 AND black ILIKE %2)").arg(wEsc, bEsc);
        if (query.ignoreColors)
        {
            QString swapped = QStringLiteral("(black ILIKE %1 AND white ILIKE %2)").arg(wEsc, bEsc);
            whereClauses << QStringLiteral("(%1 OR %2)").arg(direct, swapped);
        }
        else
        {
            whereClauses << direct;
        }
    }

    if (!query.eventName.isEmpty())
    {
        whereClauses << QStringLiteral("event ILIKE %1").arg(sqlLiteral(QStringLiteral("%") + query.eventName + QStringLiteral("%")));
    }

    if (query.minElo > 0)
    {
        whereClauses << QStringLiteral("GREATEST(COALESCE(white_rating, 0), COALESCE(black_rating, 0)) >= %1").arg(query.minElo);
    }
    if (query.maxElo > 0)
    {
        whereClauses << QStringLiteral("(COALESCE(white_rating, 0) <= %1 OR COALESCE(black_rating, 0) <= %1)").arg(query.maxElo);
    }
    if (query.minYear > 0)
    {
        whereClauses << QStringLiteral("EXTRACT(YEAR FROM utc_timestamp) >= %1").arg(query.minYear);
    }
    if (query.maxYear > 0)
    {
        whereClauses << QStringLiteral("EXTRACT(YEAR FROM utc_timestamp) <= %1").arg(query.maxYear);
    }

    QStringList resList;
    if (query.resWhiteWin) resList << QStringLiteral("'1-0'");
    if (query.resDraw) resList << QStringLiteral("'1/2-1/2'");
    if (query.resBlackWin) resList << QStringLiteral("'0-1'");
    if (resList.size() < 3)
    {
        if (resList.isEmpty() && !query.resOther) return results;
        QString cond = resList.isEmpty() ? QStringLiteral("1=0") : QStringLiteral("result IN (%1)").arg(resList.join(QLatin1Char(',')));
        if (query.resOther)
        {
            cond = QStringLiteral("(%1 OR result IS NULL OR result NOT IN ('1-0','1/2-1/2','0-1'))").arg(cond);
        }
        whereClauses << cond;
    }

    if (query.hasBoardPattern())
    {
        QString subFen = sqlLiteral(query.toSubFen());
        whereClauses << QStringLiteral(
            "matches_subfen(movedata, %1, COALESCE(fen, 'rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1'))")
            .arg(subFen);
    }

    QString sql = QStringLiteral("SELECT id FROM games");
    if (!whereClauses.isEmpty())
    {
        sql += QStringLiteral(" WHERE ") + whereClauses.join(QStringLiteral(" AND "));
    }
    sql += QStringLiteral(";");

    QVector<GameId> candidates;
    {
        QMutexLocker locker(&m_connMutex);
        if (!m_conn) return results;
        duckdb_result res;
        if (duckdb_query(m_conn, sql.toUtf8().constData(), &res) != DuckDBError)
        {
            idx_t rows = duckdb_row_count(&res);
            candidates.reserve(static_cast<int>(rows));
            for (idx_t r = 0; r < rows; ++r)
            {
                if (!duckdb_value_is_null(&res, 0, r))
                {
                    int dbId = duckdb_value_int32(&res, 0, r);
                    auto it = m_dbIdToGameId.constFind(dbId);
                    if (it != m_dbIdToGameId.constEnd())
                    {
                        candidates.append(it.value());
                    }
                }
            }
        }
        duckdb_destroy_result(&res);
    }

    bool needsMoveVerification = query.hasMaterialFilter() || query.minMove > 1 || query.maxMove < 999 || !query.ecoFrom.isEmpty() || !query.ecoTo.isEmpty();
    if (!needsMoveVerification)
    {
        for (GameId gid : candidates)
        {
            results.insert(gid);
        }
        return results;
    }

    PatternQuery noHeaders = query;
    noHeaders.whiteName.clear();
    noHeaders.blackName.clear();
    noHeaders.eventName.clear();
    noHeaders.minElo = 0;
    noHeaders.maxElo = 0;
    noHeaders.minYear = 0;
    noHeaders.maxYear = 0;
    noHeaders.resWhiteWin = noHeaders.resDraw = noHeaders.resBlackWin = noHeaders.resOther = true;

    for (GameId gid : candidates)
    {
        if (breakFlag) break;
        // Verify material / move-number / ECO constraints on DuckDB candidates
        if (!query.ecoFrom.isEmpty() || !query.ecoTo.isEmpty())
        {
            QString eco = tagValue(gid, TagNameECO).trimmed().toUpper();
            if (!query.ecoFrom.isEmpty() && eco < query.ecoFrom.trimmed().toUpper()) continue;
            if (!query.ecoTo.isEmpty() && eco > query.ecoTo.trimmed().toUpper()) continue;
        }
        if (!query.hasMaterialFilter() && query.minMove <= 1 && query.maxMove >= 999)
        {
            results.insert(gid);
            continue;
        }
        GameX g;
        if (loadGame(gid, g))
        {
            g.moveToStart();
            int ply = 0;
            while (true)
            {
                int moveNum = (ply / 2) + 1;
                if (moveNum >= query.minMove && moveNum <= query.maxMove)
                {
                    const BoardX& b = g.board();
                    bool sideOk = (query.sideToMove == 0) ||
                                  (query.sideToMove == 1 && b.toMove() == White) ||
                                  (query.sideToMove == 2 && b.toMove() == Black);
                    bool boardOk = true;
                    for (int sq = 0; sq < 64; ++sq)
                    {
                        Piece actual = b.pieceAt(static_cast<Square>(sq));
                        if ((query.board[sq] != Empty && actual != query.board[sq]) ||
                            (query.mustBeEmpty[sq] && actual != Empty))
                        {
                            boardOk = false;
                            break;
                        }
                    }
                    if (sideOk && boardOk)
                    {
                        // Check material counts
                        int wCnt[6] = {0}, bCnt[6] = {0};
                        int wLB = 0, wDB = 0, bLB = 0, bDB = 0;
                        for (int sq = 0; sq < 64; ++sq)
                        {
                            Piece p = b.pieceAt(static_cast<Square>(sq));
                            if (p >= WhiteKing && p <= WhitePawn)
                            {
                                wCnt[p - WhiteKing]++;
                                if (p == WhiteBishop) (((sq / 8) + (sq % 8)) % 2 != 0 ? wLB++ : wDB++);
                            }
                            else if (p >= BlackKing && p <= BlackPawn)
                            {
                                bCnt[p - BlackKing]++;
                                if (p == BlackBishop) (((sq / 8) + (sq % 8)) % 2 != 0 ? bLB++ : bDB++);
                            }
                        }
                        bool matOk = true;
                        for (int i = 0; i < 6; ++i)
                        {
                            if ((query.minWhite[i] >= 0 && wCnt[i] < query.minWhite[i]) ||
                                (query.maxWhite[i] >= 0 && wCnt[i] > query.maxWhite[i]) ||
                                (query.minBlack[i] >= 0 && bCnt[i] < query.minBlack[i]) ||
                                (query.maxBlack[i] >= 0 && bCnt[i] > query.maxBlack[i]))
                            {
                                matOk = false;
                                break;
                            }
                        }
                        if (matOk && query.oppositeColoredBishops)
                        {
                            bool opp = (wLB > 0 && wDB == 0 && bDB > 0 && bLB == 0) ||
                                       (wDB > 0 && wLB == 0 && bLB > 0 && bDB == 0);
                            if (!opp) matOk = false;
                        }
                        if (matOk)
                        {
                            results.insert(gid);
                            break;
                        }
                    }
                }
                if (moveNum > query.maxMove || !g.forward()) break;
                ++ply;
            }
        }
    }
    return results;
}
