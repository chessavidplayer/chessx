#include "duckdbdatabase.h"
#include "duckdb.h"
#include "tags.h"
#include "patternsearch.h"
#include <QApplication>
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QDebug>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QMutexLocker>
#include <QProgressDialog>
#include <QTextStream>
#include <QThread>
#include <QRegularExpression>

using namespace chessx;

namespace {
void logDuckDbError(const QString& context, const QString& detail)
{
    QString logPath = QDir(QCoreApplication::applicationDirPath()).filePath("duckdb_error.log");
    QFile f(logPath);
    if (f.open(QIODevice::Append | QIODevice::Text))
    {
        QTextStream out(&f);
        out << QDateTime::currentDateTime().toString(Qt::ISODate)
            << " [" << context << "] " << detail << "\n";
    }
}

QString sqlLiteral(const QString& value)
{
    QString escaped = value;
    escaped.replace('\'', "''");
    return QString("'%1'").arg(escaped);
}

QString getStringCell(duckdb_result* res, idx_t col, idx_t row)
{
    if (duckdb_value_is_null(res, col, row))
    {
        return QString();
    }
    char* val = duckdb_value_varchar(res, col, row);
    if (!val)
    {
        return QString();
    }
    QString str = QString::fromUtf8(val);
    duckdb_free(val);
    return str;
}
} // namespace

DuckDbDatabase::DuckDbDatabase()
    : Database()
    , m_db(nullptr)
    , m_conn(nullptr)
{
}

DuckDbDatabase::~DuckDbDatabase()
{
    close();
}

void DuckDbDatabase::close()
{
    if (m_conn)
    {
        duckdb_disconnect(&m_conn);
        m_conn = nullptr;
    }
    if (m_db)
    {
        duckdb_close(&m_db);
        m_db = nullptr;
    }
    m_gameDbIds.clear();
    m_dbIdToGameId.clear();
    m_index.clear();
    m_headerCache.clear();
    m_fenMatchCache.clear();
    m_moveCache.clear();
}

bool DuckDbDatabase::open(const QString& filename, bool)
{
    close();
    m_filename = filename;

    duckdb_config config;
    if (duckdb_create_config(&config) == DuckDBError)
    {
        logDuckDbError("open", "duckdb_create_config failed");
        return false;
    }
    duckdb_set_config(config, "allow_unsigned_extensions", "true");

    char* errorMsg = nullptr;
    QString nativeDbPath = QDir::toNativeSeparators(filename);
    if (duckdb_open_ext(nativeDbPath.toUtf8().constData(), &m_db, config, &errorMsg) == DuckDBError)
    {
        QString err = errorMsg ? QString::fromUtf8(errorMsg) : QStringLiteral("unknown open error");
        logDuckDbError("open_ext", nativeDbPath + " -> " + err);
        if (errorMsg)
        {
            duckdb_free(errorMsg);
        }
        duckdb_destroy_config(&config);
        return false;
    }
    duckdb_destroy_config(&config);

    if (duckdb_connect(m_db, &m_conn) == DuckDBError)
    {
        logDuckDbError("connect", "duckdb_connect failed");
        close();
        return false;
    }

    // Load aixchess.duckdb_extension from the application directory
    QString appDir = QCoreApplication::applicationDirPath();
    QString extPath = QDir(appDir).filePath("aixchess.duckdb_extension");
    if (!QFileInfo::exists(extPath))
    {
        extPath = QDir::current().filePath("aixchess.duckdb_extension");
    }

    if (QFileInfo::exists(extPath))
    {
        QString nativeExt = QDir::toNativeSeparators(extPath);
        QString loadSql = QString("LOAD %1;").arg(sqlLiteral(nativeExt));
        duckdb_result res;
        if (duckdb_query(m_conn, loadSql.toUtf8().constData(), &res) == DuckDBError)
        {
            const char* err = duckdb_result_error(&res);
            logDuckDbError("load_extension", nativeExt + " -> " + (err ? QString::fromUtf8(err) : QStringLiteral("unknown")));
            duckdb_destroy_result(&res);

            // Fallback: FORCE INSTALL then LOAD aixchess
            QString installSql = QString("FORCE INSTALL %1; LOAD aixchess;").arg(sqlLiteral(nativeExt));
            duckdb_result res2;
            if (duckdb_query(m_conn, installSql.toUtf8().constData(), &res2) == DuckDBError)
            {
                const char* err2 = duckdb_result_error(&res2);
                logDuckDbError("install_extension", err2 ? QString::fromUtf8(err2) : QStringLiteral("unknown"));
            }
            duckdb_destroy_result(&res2);
        }
        else
        {
            duckdb_destroy_result(&res);
        }
    }
    else
    {
        logDuckDbError("extension_missing", "Could not find aixchess.duckdb_extension in " + appDir);
    }
    duckdb_result tblRes;
    duckdb_query(m_conn,
        "CREATE TABLE IF NOT EXISTS games ("
        "id INTEGER PRIMARY KEY, "
        "white VARCHAR, black VARCHAR, "
        "white_rating INTEGER, black_rating INTEGER, "
        "white_title VARCHAR, black_title VARCHAR, "
        "result VARCHAR, utc_timestamp TIMESTAMP, "
        "event VARCHAR, site VARCHAR, round VARCHAR, "
        "ply_count INTEGER, fen VARCHAR, eco VARCHAR, "
        "movedata BLOB);",
        &tblRes);
    duckdb_destroy_result(&tblRes);

    return true;
}

bool DuckDbDatabase::parseFile()
{
    QMutexLocker locker(&m_connMutex);
    if (!m_conn) return false;
    m_index.init();
    m_gameDbIds.clear();
    m_dbIdToGameId.clear();
    m_headerCache.clear();
    m_fenMatchCache.clear();
    m_moveCache.clear();

    m_hasEcoColumn = false;
    {
        duckdb_result infoRes;
        if (duckdb_query(m_conn, "PRAGMA table_info('games');", &infoRes) != DuckDBError)
        {
            for (idx_t r = 0, rows = duckdb_row_count(&infoRes); r < rows; ++r)
            {
                if (getStringCell(&infoRes, 1, r).compare(QStringLiteral("eco"), Qt::CaseInsensitive) == 0)
                {
                    m_hasEcoColumn = true;
                    break;
                }
            }
        }
        duckdb_destroy_result(&infoRes);
    }

    QString selectSql = m_hasEcoColumn
        ? QStringLiteral("SELECT id, white, black, CAST(white_rating AS INT), CAST(black_rating AS INT), result, strftime(utc_timestamp, '%Y.%m.%d'), event, site, round, CAST(ply_count AS INT), eco FROM games ORDER BY id ASC;")
        : QStringLiteral("SELECT id, white, black, CAST(white_rating AS INT), CAST(black_rating AS INT), result, strftime(utc_timestamp, '%Y.%m.%d'), event, site, round, CAST(ply_count AS INT) FROM games ORDER BY id ASC;");

    duckdb_result res;
    if (duckdb_query(m_conn, selectSql.toUtf8().constData(), &res) == DuckDBError)
    {
        duckdb_destroy_result(&res);
        return false;
    }

    auto readStr = [](duckdb_vector vec, idx_t row) -> QString {
        if (duckdb_validity_row_is_valid(duckdb_vector_get_validity(vec), row))
        {
            duckdb_string_t s = static_cast<duckdb_string_t*>(duckdb_vector_get_data(vec))[row];
            return QString::fromUtf8(duckdb_string_t_data(&s), static_cast<int>(duckdb_string_t_length(s)));
        }
        return QString();
    };

    while (duckdb_data_chunk chunk = duckdb_fetch_chunk(res))
    {
        idx_t n = duckdb_data_chunk_get_size(chunk);
        int* ids = static_cast<int*>(duckdb_vector_get_data(duckdb_data_chunk_get_vector(chunk, 0)));
        duckdb_vector wVec = duckdb_data_chunk_get_vector(chunk, 1);
        duckdb_vector bVec = duckdb_data_chunk_get_vector(chunk, 2);
        int* wElos = static_cast<int*>(duckdb_vector_get_data(duckdb_data_chunk_get_vector(chunk, 3)));
        int* bElos = static_cast<int*>(duckdb_vector_get_data(duckdb_data_chunk_get_vector(chunk, 4)));
        uint64_t* wVal = duckdb_vector_get_validity(duckdb_data_chunk_get_vector(chunk, 3));
        uint64_t* bVal = duckdb_vector_get_validity(duckdb_data_chunk_get_vector(chunk, 4));
        duckdb_vector rVec = duckdb_data_chunk_get_vector(chunk, 5);
        duckdb_vector dVec = duckdb_data_chunk_get_vector(chunk, 6);
        duckdb_vector eVec = duckdb_data_chunk_get_vector(chunk, 7);
        duckdb_vector sVec = duckdb_data_chunk_get_vector(chunk, 8);
        duckdb_vector rndVec = duckdb_data_chunk_get_vector(chunk, 9);
        int* plies = static_cast<int*>(duckdb_vector_get_data(duckdb_data_chunk_get_vector(chunk, 10)));
        uint64_t* plyVal = duckdb_vector_get_validity(duckdb_data_chunk_get_vector(chunk, 10));
        duckdb_vector ecoVec = m_hasEcoColumn ? duckdb_data_chunk_get_vector(chunk, 11) : nullptr;

        for (idx_t r = 0; r < n; ++r)
        {
            GameId gid = m_index.add();
            m_gameDbIds.append(ids[r]);
            m_dbIdToGameId.insert(ids[r], gid);
            QString w = readStr(wVec, r), b = readStr(bVec, r), gr = readStr(rVec, r), dt = readStr(dVec, r), ev = readStr(eVec, r);
            QString st = readStr(sVec, r), rnd = readStr(rndVec, r);

            m_index.setTag_nolock(TagNameWhite, w.isEmpty() ? QStringLiteral("?") : w, gid);
            m_index.setTag_nolock(TagNameBlack, b.isEmpty() ? QStringLiteral("?") : b, gid);
            if (duckdb_validity_row_is_valid(wVal, r) && wElos[r] > 0) m_index.setTag_nolock(TagNameWhiteElo, QString::number(wElos[r]), gid);
            if (duckdb_validity_row_is_valid(bVal, r) && bElos[r] > 0) m_index.setTag_nolock(TagNameBlackElo, QString::number(bElos[r]), gid);
            m_index.setTag_nolock(TagNameResult, gr.isEmpty() ? QStringLiteral("*") : gr, gid);
            if (!dt.isEmpty()) m_index.setTag_nolock(TagNameDate, dt, gid);
            if (!ev.isEmpty()) m_index.setTag_nolock(TagNameEvent, ev, gid);
            if (!st.isEmpty()) m_index.setTag_nolock(TagNameSite, st, gid);
            if (!rnd.isEmpty()) m_index.setTag_nolock(TagNameRound, rnd, gid);
            if (duckdb_validity_row_is_valid(plyVal, r) && plies[r] > 0)
            {
                m_index.setTag_nolock(TagNamePlyCount, QString::number(plies[r]), gid);
                m_index.setTag_nolock(TagNameLength, QString::number((plies[r] + 1) / 2), gid);
            }
            if (ecoVec)
            {
                QString eco = readStr(ecoVec, r);
                if (!eco.isEmpty()) m_index.setTag_nolock(TagNameECO, eco, gid);
            }
            m_index.setValidFlag(gid, true);
        }
        duckdb_destroy_data_chunk(&chunk);
    }
    duckdb_destroy_result(&res);
    return true;
}

const QHash<QString, QString>& DuckDbDatabase::ensureGameHeaders(GameId gameId) const
{
    static const QHash<QString, QString> s_empty;
    QMutexLocker locker(&m_connMutex);
    auto it = m_headerCache.constFind(gameId);
    if (it != m_headerCache.constEnd())
    {
        return it.value();
    }

    if (!m_conn || gameId >= static_cast<GameId>(m_gameDbIds.size()))
    {
        return s_empty;
    }

    int dbId = m_gameDbIds.at(static_cast<int>(gameId));
    QString sql = QString(
        "SELECT event, site, round, fen, white, black, "
        "white_rating, black_rating, white_title, black_title, "
        "result, ply_count, strftime(utc_timestamp, '%Y.%m.%d') AS date_str%1 "
        "FROM games WHERE id = %2;")
        .arg(m_hasEcoColumn ? QStringLiteral(", eco") : QString(), QString::number(dbId));

    QHash<QString, QString> tags;
    duckdb_result res;
    if (duckdb_query(m_conn, sql.toUtf8().constData(), &res) != DuckDBError && duckdb_row_count(&res) > 0)
    {
        QString event = getStringCell(&res, 0, 0);
        QString site = getStringCell(&res, 1, 0);
        QString round = getStringCell(&res, 2, 0);
        QString fen = getStringCell(&res, 3, 0);
        QString white = getStringCell(&res, 4, 0);
        QString black = getStringCell(&res, 5, 0);
        int whiteElo = duckdb_value_is_null(&res, 6, 0) ? 0 : duckdb_value_int32(&res, 6, 0);
        int blackElo = duckdb_value_is_null(&res, 7, 0) ? 0 : duckdb_value_int32(&res, 7, 0);
        QString whiteTitle = getStringCell(&res, 8, 0);
        QString blackTitle = getStringCell(&res, 9, 0);
        QString result = getStringCell(&res, 10, 0);
        int plyCount = duckdb_value_is_null(&res, 11, 0) ? 0 : duckdb_value_int32(&res, 11, 0);
        QString dateStr = getStringCell(&res, 12, 0);

        if (!event.isEmpty()) tags.insert(TagNameEvent, event);
        if (!site.isEmpty()) tags.insert(TagNameSite, site);
        if (!round.isEmpty()) tags.insert(TagNameRound, round);
        if (!fen.isEmpty()) tags.insert(TagNameFEN, fen);
        tags.insert(TagNameWhite, white.isEmpty() ? QStringLiteral("?") : white);
        tags.insert(TagNameBlack, black.isEmpty() ? QStringLiteral("?") : black);
        if (whiteElo > 0) tags.insert(TagNameWhiteElo, QString::number(whiteElo));
        if (blackElo > 0) tags.insert(TagNameBlackElo, QString::number(blackElo));
        if (!whiteTitle.isEmpty()) tags.insert(QStringLiteral("WhiteTitle"), whiteTitle);
        if (!blackTitle.isEmpty()) tags.insert(QStringLiteral("BlackTitle"), blackTitle);
        tags.insert(TagNameResult, result.isEmpty() ? QStringLiteral("*") : result);
        if (plyCount > 0)
        {
            tags.insert(TagNamePlyCount, QString::number(plyCount));
            tags.insert(TagNameLength, QString::number((plyCount + 1) / 2));
        }

        if (!dateStr.isEmpty()) tags.insert(TagNameDate, dateStr);
        if (m_hasEcoColumn)
        {
            QString ecoVal = getStringCell(&res, 13, 0);
            if (!ecoVal.isEmpty()) tags.insert(TagNameECO, ecoVal);
        }
    }
    duckdb_destroy_result(&res);

    if (m_headerCache.size() > 10000)
    {
        m_headerCache.clear();
    }
    return m_headerCache.insert(gameId, tags).value();
}

QString DuckDbDatabase::tagValue(GameId gameId, const QString& tag) const
{
    return ensureGameHeaders(gameId).value(tag);
}

QString DuckDbDatabase::tagValue(GameId gameId, TagIndex tag) const
{
    return Database::tagValue(gameId, tag);
}

void DuckDbDatabase::loadGameHeaders(GameId gameId, GameX& game) const
{
    const auto& tags = ensureGameHeaders(gameId);
    for (auto it = tags.constBegin(); it != tags.constEnd(); ++it)
    {
        game.setTag(it.key(), it.value());
    }
}

bool DuckDbDatabase::loadGame(GameId gameId, GameX& game)
{
    if (gameId >= static_cast<GameId>(m_gameDbIds.size()))
    {
        return false;
    }
    game.clear();
    loadGameHeaders(gameId, game);
    loadGameMoves(gameId, game);
    return true;
}

void DuckDbDatabase::loadGameMoves(GameId gameId, GameX& game)
{
    QMutexLocker locker(&m_connMutex);
    if (!m_conn || gameId >= static_cast<GameId>(m_gameDbIds.size()))
    {
        return;
    }

    QString fen = m_headerCache.value(gameId).value(TagNameFEN);
    if (!fen.isEmpty())
    {
        BoardX b;
        if (b.fromFen(fen))
        {
            game.setStartingBoard(b, QString(), b.chess960());
        }
    }

    int dbId = m_gameDbIds.at(static_cast<int>(gameId));
    QString sql = QString("SELECT to_pgn(movedata) FROM games WHERE id = %1;").arg(dbId);

    duckdb_result res;
    if (duckdb_query(m_conn, sql.toUtf8().constData(), &res) != DuckDBError && duckdb_row_count(&res) > 0)
    {
        QString pgnMoves = getStringCell(&res, 0, 0);
        for (const QString& rawTok : pgnMoves.split(QLatin1Char(' '), Qt::SkipEmptyParts))
        {
            QString tok = rawTok;
            int dotPos = tok.lastIndexOf(QLatin1Char('.'));
            if (dotPos >= 0)
            {
                tok = tok.mid(dotPos + 1);
            }
            if (tok.isEmpty() || tok == QStringLiteral("1-0") || tok == QStringLiteral("0-1") ||
                tok == QStringLiteral("1/2-1/2") || tok == QStringLiteral("*"))
            {
                continue;
            }
            game.dbAddSanMove(tok, QString());
        }
    }
    duckdb_destroy_result(&res);

    QString eco = m_headerCache.value(gameId).value(TagNameECO);
    if (eco.isEmpty())
    {
        eco = game.ecoClassify().left(3);
        if (!eco.isEmpty())
        {
            m_headerCache[gameId].insert(TagNameECO, eco);
        }
    }
    if (!eco.isEmpty())
    {
        game.setTag(TagNameECO, eco);
    }
}

int DuckDbDatabase::findPosition(GameId index, const BoardX& position)
{
    QMutexLocker locker(&m_connMutex);
    if (!m_conn || index >= static_cast<GameId>(m_gameDbIds.size()))
    {
        return NO_MOVE;
    }

    QString fen = position.toFen();
    auto it = m_fenMatchCache.constFind(fen);
    if (it == m_fenMatchCache.constEnd())
    {
        QSet<int> matchedIds;
        QString sql = QString(
            "SELECT id FROM games "
            "WHERE matches_fen(movedata, %1, COALESCE(fen, 'rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1'));")
            .arg(sqlLiteral(fen));

        duckdb_result res;
        if (duckdb_query(m_conn, sql.toUtf8().constData(), &res) != DuckDBError)
        {
            idx_t rows = duckdb_row_count(&res);
            matchedIds.reserve(static_cast<int>(rows));
            for (idx_t r = 0; r < rows; ++r)
            {
                if (!duckdb_value_is_null(&res, 0, r))
                {
                    matchedIds.insert(duckdb_value_int32(&res, 0, r));
                }
            }
        }
        duckdb_destroy_result(&res);
        it = m_fenMatchCache.insert(fen, matchedIds);
    }

    int dbId = m_gameDbIds.at(static_cast<int>(index));
    return it->contains(dbId) ? 1 : NO_MOVE;
}

void DuckDbDatabase::findPosition(const BoardX& position, PositionSearchOptions options, const QList<GameId>& games, QList<MoveId>& output, QMap<Move, MoveData>& stats)
{
    Q_UNUSED(options);
    getMoveMapForBoard(position, stats);
    for (GameId gid : games)
    {
        if (m_break)
        {
            break;
        }
        if (findPosition(gid, position) != NO_MOVE)
        {
            output.append(static_cast<MoveId>(gid));
        }
    }
}

unsigned int DuckDbDatabase::getMoveMapForBoard(const BoardX& board, QMap<Move, MoveData>& moves)
{
    QMutexLocker locker(&m_connMutex);
    if (!m_conn)
    {
        return 0;
    }

    QString fen = board.toFen();
    auto cachedIt = m_moveCache.constFind(fen);
    if (cachedIt != m_moveCache.constEnd())
    {
        moves = cachedIt->moves;
        return cachedIt->totalGames;
    }

    QString sql = QString(
        "SELECT next_move, COUNT(*) AS total, "
        "SUM(CASE WHEN result='1-0' THEN 1 ELSE 0 END), "
        "SUM(CASE WHEN result='1/2-1/2' THEN 1 ELSE 0 END), "
        "SUM(CASE WHEN result='0-1' THEN 1 ELSE 0 END), "
        "CAST(AVG(NULLIF((COALESCE(white_rating,0)+COALESCE(black_rating,0))/2,0)) AS INT), "
        "CAST(MIN(EXTRACT(YEAR FROM utc_timestamp)) AS INT), "
        "CAST(MAX(EXTRACT(YEAR FROM utc_timestamp)) AS INT), "
        "CAST(AVG(EXTRACT(YEAR FROM utc_timestamp)) AS INT) "
        "FROM (SELECT next_move_at_fen(movedata, %1, 'rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1') AS next_move, result, white_rating, black_rating, utc_timestamp "
        "FROM games WHERE movedata IS NOT NULL AND octet_length(movedata) > 1 AND (fen IS NULL OR fen = '') AND is_valid_movedata(movedata)) "
        "WHERE next_move IS NOT NULL AND next_move <> '' GROUP BY next_move;")
        .arg(sqlLiteral(fen));

    duckdb_result res;
    if (duckdb_query(m_conn, sql.toUtf8().constData(), &res) == DuckDBError)
    {
        const char* err = duckdb_result_error(&res);
        logDuckDbError("getMoveMapForBoard", err ? QString::fromUtf8(err) : QStringLiteral("unknown"));
        duckdb_destroy_result(&res);
        return 0;
    }

    unsigned int totalGames = 0;
    idx_t rowCount = duckdb_row_count(&res);
    for (idx_t r = 0; r < rowCount; ++r)
    {
        QString san = getStringCell(&res, 0, r);
        if (san.isEmpty())
        {
            continue;
        }
        Move m = board.parseMove(san);
        if (!m.isLegal())
        {
            continue;
        }

        int cnt = duckdb_value_is_null(&res, 1, r) ? 0 : duckdb_value_int32(&res, 1, r);
        int w = duckdb_value_is_null(&res, 2, r) ? 0 : duckdb_value_int32(&res, 2, r);
        int d = duckdb_value_is_null(&res, 3, r) ? 0 : duckdb_value_int32(&res, 3, r);
        int b = duckdb_value_is_null(&res, 4, r) ? 0 : duckdb_value_int32(&res, 4, r);
        int elo = duckdb_value_is_null(&res, 5, r) ? 0 : duckdb_value_int32(&res, 5, r);
        int firstYr = duckdb_value_is_null(&res, 6, r) ? 0 : duckdb_value_int32(&res, 6, r);
        int lastYr = duckdb_value_is_null(&res, 7, r) ? 0 : duckdb_value_int32(&res, 7, r);
        int avgYr = duckdb_value_is_null(&res, 8, r) ? 0 : duckdb_value_int32(&res, 8, r);
        MoveData md;
        md.san = board.moveToSan(m);
        md.localsan = board.moveToSan(m, true);
        md.move = m;
        md.results.update(WhiteWin, static_cast<size_t>(qMax(0, w)));
        md.results.update(Draw, static_cast<size_t>(qMax(0, d)));
        md.results.update(BlackWin, static_cast<size_t>(qMax(0, b)));
        md.results.update(ResultUnknown, static_cast<size_t>(qMax(0, cnt - w - d - b)));
        if (elo > 0)
        {
            md.rating.update(elo, static_cast<size_t>(qMax(1, cnt)));
        }
        if (firstYr > 0)
        {
            md.year.update(firstYr, 1);
            md.lastYear.update(firstYr, 1);
        }
        if (lastYr > 0)
        {
            md.year.update(lastYr, 1);
            md.lastYear.update(lastYr, 1);
        }
        if (avgYr > 0 && cnt > 2)
        {
            md.year.update(avgYr, static_cast<size_t>(cnt - 2));
            md.lastYear.update(avgYr, static_cast<size_t>(cnt - 2));
        }
        moves.insert(m, md);
        totalGames += static_cast<unsigned int>(cnt);
    }
    CachedMoveStats cached;
    cached.moves = moves;
    cached.totalGames = totalGames;
    m_moveCache.insert(fen, cached);
    duckdb_destroy_result(&res);
    return totalGames;
}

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
    if (m_hasEcoColumn && !query.ecoFrom.isEmpty())
    {
        whereClauses << QStringLiteral("UPPER(eco) >= %1").arg(sqlLiteral(query.ecoFrom.trimmed().toUpper()));
    }
    if (m_hasEcoColumn && !query.ecoTo.isEmpty())
    {
        whereClauses << QStringLiteral("UPPER(eco) <= %1").arg(sqlLiteral(query.ecoTo.trimmed().toUpper()));
    }

        if (query.minWhiteElo > 0)
    {
        whereClauses << QStringLiteral("COALESCE(white_rating, 0) >= %1").arg(query.minWhiteElo);
    }
    if (query.maxWhiteElo > 0)
    {
        whereClauses << QStringLiteral("COALESCE(white_rating, 0) > 0 AND white_rating <= %1").arg(query.maxWhiteElo);
    }
    if (query.minBlackElo > 0)
    {
        whereClauses << QStringLiteral("COALESCE(black_rating, 0) >= %1").arg(query.minBlackElo);
    }
    if (query.maxBlackElo > 0)
    {
        whereClauses << QStringLiteral("COALESCE(black_rating, 0) > 0 AND black_rating <= %1").arg(query.maxBlackElo);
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
        whereClauses << QStringLiteral("matches_subfen(movedata, %1)").arg(subFen);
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

            bool needsMoveVerification = query.hasMaterialFilter() || query.sideToMove != 0 || query.minMove > 1 || query.maxMove < 999 || (!m_hasEcoColumn && (!query.ecoFrom.isEmpty() || !query.ecoTo.isEmpty()));
    if (!needsMoveVerification)
    {
        for (GameId gid : candidates)
        {
            results.insert(gid);
        }
        return results;
    }

    for (GameId gid : candidates)
    {
        if (breakFlag) break;
        if (!m_hasEcoColumn && (!query.ecoFrom.isEmpty() || !query.ecoTo.isEmpty()))
        {
            QString eco = tagValue(gid, TagNameECO).trimmed().toUpper();
            if (!query.ecoFrom.isEmpty() && eco < query.ecoFrom.trimmed().toUpper()) continue;
            if (!query.ecoTo.isEmpty() && eco > query.ecoTo.trimmed().toUpper()) continue;
        }
        if (!query.hasMaterialFilter() && query.sideToMove == 0 && query.minMove <= 1 && query.maxMove >= 999)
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

bool DuckDbDatabase::classifyEco()
{
    if (!m_conn || m_gameDbIds.isEmpty()) return false;
    const int total = m_gameDbIds.size();
    QProgressDialog progress(tr("Classifying ECO codes..."), tr("Cancel"), 0, total, QApplication::activeWindow());
    progress.setWindowModality(Qt::WindowModal);
    progress.setMinimumDuration(0);
    progress.setValue(0);

    bool ok = false;
    QEventLoop loop;
    QThread* worker = QThread::create([this, total, &ok, &progress]() {
        QMutexLocker locker(&m_connMutex);
        duckdb_result r;
        if (duckdb_query(m_conn, "ALTER TABLE games ADD COLUMN IF NOT EXISTS eco VARCHAR;", &r) == DuckDBError) { duckdb_destroy_result(&r); return; }
        duckdb_destroy_result(&r);
        QVector<QPair<int, QString>> updates;
        updates.reserve(10000);
        const int batchSize = 500;
        for (int offset = 0; offset < total; offset += batchSize)
        {
            if (progress.wasCanceled()) break;
            QMetaObject::invokeMethod(&progress, "setValue", Qt::QueuedConnection, Q_ARG(int, offset));
            int minId = m_gameDbIds[offset];
            int maxId = m_gameDbIds[qMin(offset + batchSize, total) - 1];
            QString q = QString("SELECT id, to_pgn(movedata) FROM games WHERE id BETWEEN %1 AND %2 AND (eco IS NULL OR eco = '');").arg(minId).arg(maxId);
            duckdb_result res;
            if (duckdb_query(m_conn, q.toUtf8().constData(), &res) == DuckDBError) { duckdb_destroy_result(&res); continue; }
            while (duckdb_data_chunk chunk = duckdb_fetch_chunk(res))
            {
                idx_t n = duckdb_data_chunk_get_size(chunk);
                auto* ids = static_cast<int*>(duckdb_vector_get_data(duckdb_data_chunk_get_vector(chunk, 0)));
                auto pgnCol = duckdb_data_chunk_get_vector(chunk, 1);
                for (idx_t row = 0; row < n; ++row) {
                                        if (!duckdb_validity_row_is_valid(duckdb_vector_get_validity(pgnCol), row)) continue;
                    auto* sv = static_cast<duckdb_string_t*>(duckdb_vector_get_data(pgnCol));
                    QString moves = QString::fromUtf8(duckdb_string_t_data(&sv[row]), static_cast<int>(duckdb_string_t_length(sv[row])));
                    GameX g; int ply = 0;
                    for (QString tok : moves.split(' ', Qt::SkipEmptyParts)) {
                        int d = tok.lastIndexOf('.'); if (d >= 0) tok = tok.mid(d + 1);
                        if (tok.isEmpty() || tok == QStringLiteral("1-0") || tok == QStringLiteral("0-1") || tok == QStringLiteral("1/2-1/2") || tok == QStringLiteral("*")) continue;
                        g.dbAddSanMove(tok, QString()); if (++ply >= 36) break;
                    }
                    QString eco = g.ecoClassify().left(3);
                    if (!eco.isEmpty()) updates.append({ids[row], eco});
                }
                duckdb_destroy_data_chunk(&chunk);
            }
            duckdb_destroy_result(&res);
                        if (updates.size() >= 10000 || offset + batchSize >= total) {
                duckdb_query(m_conn, "BEGIN TRANSACTION;", &r); duckdb_destroy_result(&r);
                for (const auto& u : updates) {
                    QString sq = QString("UPDATE games SET eco=%1 WHERE id=%2;").arg(sqlLiteral(u.second)).arg(u.first);
                    duckdb_query(m_conn, sq.toUtf8().constData(), &r); duckdb_destroy_result(&r);
                }
                duckdb_query(m_conn, "COMMIT;", &r); duckdb_destroy_result(&r);
                updates.clear();
            }

        }
            duckdb_query(m_conn, "CHECKPOINT;", &r); duckdb_destroy_result(&r);
            ok = !progress.wasCanceled();
        });
    QObject::connect(worker, &QThread::finished, &loop, &QEventLoop::quit);
    QObject::connect(worker, &QThread::finished, worker, &QObject::deleteLater);
    progress.show();
    worker->start();

    loop.exec();
    if (ok) parseFile();
    return ok;
}
    
namespace
{
int aixPieceRank(Piece p)
{
    PieceType pt = pieceType(p);
    return pt == Pawn ? 0 : pt == Knight ? 1 : pt == Bishop ? 2 : pt == Rook ? 3 : pt == Queen ? 4 : 5;
}

QByteArray encodeAixMoveData(const GameX& game, int& outPlyCount)
{
    QByteArray blob;
    blob.append('\x00');
    GameX g = game;
    g.moveToStart();
    outPlyCount = 0;

        while (!g.atLineEnd())
    {
        BoardX b = g.board();
        g.forward();
        Move played = g.move();
        ++outPlyCount;

        auto aixToSq = [](const Move& m) -> int {
            if (m.isCastling())
            {
                if (m.to() == g1) return h1;
                if (m.to() == c1) return a1;
                if (m.to() == g8) return h8;
                if (m.to() == c8) return a8;
            }
            return static_cast<int>(m.to());
        };

        struct Cand { Move m; int pieceKey; int fromKey; int toKey; int promoKey; };
        QVector<Cand> legalMoves;
        for (int from = 0; from < 64; ++from)
        {
            Square fSq = static_cast<Square>(from);
            Piece p = b.pieceAt(fSq);
            if (p == Empty) continue;
            if ((b.toMove() == White && p >= BlackKing) || (b.toMove() == Black && p <= WhitePawn)) continue;

            for (int to = 0; to < 64; ++to)
            {
                Square tSq = static_cast<Square>(to);
                Move m = b.prepareMove(fSq, tSq);
                if (!m.isLegal()) continue;
                if (m.isPromotion())
                {
                    const PieceType promos[4] = {Queen, Rook, Bishop, Knight};
                    for (int pi = 0; pi < 4; ++pi)
                    {
                        Move pm = m;
                        pm.setPromoted(promos[pi]);
                        legalMoves.append({pm, aixPieceRank(p), from, aixToSq(pm), pi});
                    }
                }
                else
                {
                    legalMoves.append({m, aixPieceRank(p), from, aixToSq(m), -1});
                }
            }
        }
        std::sort(legalMoves.begin(), legalMoves.end(), [](const Cand& a, const Cand& b) {
            if (a.pieceKey != b.pieceKey) return a.pieceKey < b.pieceKey;
            if (a.fromKey != b.fromKey) return a.fromKey < b.fromKey;
            if (a.toKey != b.toKey) return a.toKey < b.toKey;
            return a.promoKey < b.promoKey;
        });

        int idx = 0;
        for (int i = 0; i < legalMoves.size(); ++i)
        {
            if (legalMoves[i].m.from() == played.from() && legalMoves[i].m.to() == played.to() &&
                legalMoves[i].m.promotedPiece() == played.promotedPiece())
            {
                idx = i;
                break;
            }
        }
        blob.append(static_cast<char>(idx & 0xFF));
    }
    return blob;
}

QString toDuckDbBlobLiteral(const QByteArray& bytes)
{
    QString hex;
    hex.reserve(bytes.size() * 4 + 8);
    hex.append(QStringLiteral("'"));
    for (unsigned char c : bytes)
    {
        hex.append(QStringLiteral("\\x%1").arg(c, 2, 16, QLatin1Char('0')));
    }
    hex.append(QStringLiteral("'::BLOB"));
    return hex;
}
QString verifiedBlobSql(duckdb_database db, const QString& rawBlobSql)
{
    if (!db) return QStringLiteral("NULL");
    duckdb_connection tmpConn = nullptr;
    if (duckdb_connect(db, &tmpConn) == DuckDBError) return QStringLiteral("NULL");
    QString extFile = QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("aixchess.duckdb_extension"));
    if (!QFileInfo::exists(extFile)) extFile = QDir::current().filePath(QStringLiteral("aixchess.duckdb_extension"));
    duckdb_result loadRes;
    QString loadCmd = QFileInfo::exists(extFile)
        ? QString("LOAD %1;").arg(sqlLiteral(QDir::toNativeSeparators(extFile)))
        : QStringLiteral("LOAD aixchess;");
    duckdb_query(tmpConn, loadCmd.toUtf8().constData(), &loadRes);
    duckdb_destroy_result(&loadRes);
    QString check = QString("SELECT next_move_at_fen(%1, '8/8/8/8/8/8/8/8 w - - 0 1', 'rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1');").arg(rawBlobSql);
    duckdb_result res;
    bool valid = (duckdb_query(tmpConn, check.toUtf8().constData(), &res) != DuckDBError);
    duckdb_destroy_result(&res);
    duckdb_disconnect(&tmpConn);
    return valid ? rawBlobSql : QStringLiteral("NULL");
}

} // namespace

bool DuckDbDatabase::remove(GameId gameId)
{
    if (gameId >= static_cast<GameId>(m_gameDbIds.size())) return false;
    m_index.setDeleted(gameId, true);
    return true;
}

bool DuckDbDatabase::undelete(GameId gameId)
{
    if (gameId >= static_cast<GameId>(m_gameDbIds.size())) return false;
    m_index.setDeleted(gameId, false);
    return true;
}

bool DuckDbDatabase::compact()
{
    QStringList idsToDelete;
    for (GameId gid = 0; gid < static_cast<GameId>(m_gameDbIds.size()); ++gid)
    {
        if (m_index.deleted(gid))
        {
            idsToDelete << QString::number(m_gameDbIds[gid]);
        }
    }
    if (idsToDelete.isEmpty()) return true;
    {
        QMutexLocker locker(&m_connMutex);
        if (!m_conn) return false;
        duckdb_result r;
        QString sql = QStringLiteral("DELETE FROM games WHERE id IN (%1);").arg(idsToDelete.join(QLatin1Char(',')));
        bool ok = (duckdb_query(m_conn, sql.toUtf8().constData(), &r) != DuckDBError);
        duckdb_destroy_result(&r);
        if (!ok) return false;
        duckdb_query(m_conn, "CHECKPOINT;", &r);
        duckdb_destroy_result(&r);
    }
    return parseFile();
}

void DuckDbDatabase::startTransaction(bool bStart)
{
    QMutexLocker locker(&m_connMutex);
    if (!m_conn) return;
    duckdb_result r;
    if (bStart && !m_inTransaction)
    {
        m_nextInsertId = m_gameDbIds.isEmpty() ? 1 : (m_gameDbIds.last() + 1);
        duckdb_query(m_conn, "BEGIN TRANSACTION;", &r); duckdb_destroy_result(&r);
        m_inTransaction = true;
    }
    else if (!bStart && m_inTransaction)
    {
        duckdb_query(m_conn, "COMMIT;", &r); duckdb_destroy_result(&r);
        duckdb_query(m_conn, "CHECKPOINT;", &r); duckdb_destroy_result(&r);
        m_inTransaction = false;
        locker.unlock();
        parseFile();
    }
}

bool DuckDbDatabase::appendGame(const GameX& game)
{
    int plyCount = 0;
    QString blobSql = toDuckDbBlobLiteral(encodeAixMoveData(game, plyCount));
    QString dt = game.tag(TagNameDate).trimmed();
    dt.replace(QLatin1Char('.'), QLatin1Char('-'));
    QString tsSql = (dt.length() == 10 && !dt.contains(QLatin1Char('?'))) ? sqlLiteral(dt + QStringLiteral(" 00:00:00")) : QStringLiteral("NULL");
    QString eco = game.tag(TagNameECO).left(3);
    if (eco.isEmpty()) eco = const_cast<GameX&>(game).ecoClassify().left(3);
    QMutexLocker locker(&m_connMutex);
    if (!m_conn) return false;
    QString safeBlobSql = verifiedBlobSql(m_db, blobSql);
    QString idSql = m_inTransaction ? QString::number(m_nextInsertId++) : QStringLiteral("(SELECT COALESCE(MAX(id),0)+1 FROM games)");
    QString sql = QString(
        "INSERT INTO games (id, white, black, white_rating, black_rating, white_title, black_title, result, utc_timestamp, event, site, round, ply_count, fen, eco, movedata) "
        "VALUES (%1,%2,%3,%4,%5,%6,%7,%8,%9,%10,%11,%12,%13,%14,%15,%16);")
        .arg(idSql, sqlLiteral(game.tag(TagNameWhite)), sqlLiteral(game.tag(TagNameBlack)),
             QString::number(game.tag(TagNameWhiteElo).toInt()), QString::number(game.tag(TagNameBlackElo).toInt()),
             sqlLiteral(game.tag(QStringLiteral("WhiteTitle"))), sqlLiteral(game.tag(QStringLiteral("BlackTitle"))),
             sqlLiteral(game.tag(TagNameResult)), tsSql, sqlLiteral(game.tag(TagNameEvent)))
        .arg(sqlLiteral(game.tag(TagNameSite)), sqlLiteral(game.tag(TagNameRound)),
             QString::number(plyCount), game.tag(TagNameFEN).trimmed().isEmpty() ? QStringLiteral("NULL") : sqlLiteral(game.tag(TagNameFEN).trimmed()), sqlLiteral(eco), safeBlobSql);
    duckdb_result r;
    if (duckdb_query(m_conn, sql.toUtf8().constData(), &r) == DuckDBError)
    {
        const char* err = duckdb_result_error(&r);
        logDuckDbError("appendGame", err ? QString::fromUtf8(err) : QStringLiteral("unknown"));
        duckdb_destroy_result(&r);
        return false;
    }
    duckdb_destroy_result(&r);
    if (!m_inTransaction) { locker.unlock(); parseFile(); }
    return true;
}

bool DuckDbDatabase::replace(GameId gameId, GameX& game)
{
    if (gameId >= static_cast<GameId>(m_gameDbIds.size())) return false;
    int plyCount = 0;
    QString blobSql = toDuckDbBlobLiteral(encodeAixMoveData(game, plyCount));
    QString dt = game.tag(TagNameDate).trimmed();
    dt.replace(QLatin1Char('.'), QLatin1Char('-'));
    QString tsSql = (dt.length() == 10 && !dt.contains(QLatin1Char('?'))) ? sqlLiteral(dt + QStringLiteral(" 00:00:00")) : QStringLiteral("NULL");
    QString eco = game.tag(TagNameECO).left(3);
    if (eco.isEmpty()) eco = game.ecoClassify().left(3);
    QMutexLocker locker(&m_connMutex);
    if (!m_conn) return false;
    QString safeBlobSql = verifiedBlobSql(m_db, blobSql);
    QString sql = QString(
        "UPDATE games SET white=%1, black=%2, white_rating=%3, black_rating=%4, "
        "white_title=%5, black_title=%6, result=%7, utc_timestamp=%8, "
        "event=%9, site=%10, round=%11, ply_count=%12, fen=%13, eco=%14, movedata=%15 WHERE id=%16;")
        .arg(sqlLiteral(game.tag(TagNameWhite)), sqlLiteral(game.tag(TagNameBlack)),
             QString::number(game.tag(TagNameWhiteElo).toInt()), QString::number(game.tag(TagNameBlackElo).toInt()),
             sqlLiteral(game.tag(QStringLiteral("WhiteTitle"))), sqlLiteral(game.tag(QStringLiteral("BlackTitle"))),
             sqlLiteral(game.tag(TagNameResult)), tsSql)
        .arg(sqlLiteral(game.tag(TagNameEvent)), sqlLiteral(game.tag(TagNameSite)),
             sqlLiteral(game.tag(TagNameRound)), QString::number(plyCount),
             game.tag(TagNameFEN).trimmed().isEmpty() ? QStringLiteral("NULL") : sqlLiteral(game.tag(TagNameFEN).trimmed()), sqlLiteral(eco), safeBlobSql, QString::number(m_gameDbIds[gameId]));
    duckdb_result r;
    bool ok = (duckdb_query(m_conn, sql.toUtf8().constData(), &r) != DuckDBError);
    duckdb_destroy_result(&r);
    if (ok) { m_headerCache.remove(gameId); m_moveCache.clear(); m_fenMatchCache.clear(); }
    return ok;
}

