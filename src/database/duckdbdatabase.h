#ifndef DUCKDBDATABASE_H_INCLUDED
#define DUCKDBDATABASE_H_INCLUDED

#include "database.h"
#include <QHash>
#include <QMap>
#include <QVector>

struct _duckdb_database;
struct _duckdb_connection;

class DuckDbDatabase : public Database
{
    Q_OBJECT
public:
    DuckDbDatabase();
    ~DuckDbDatabase() override;

    bool open(const QString& filename, bool utf8) override;
    bool parseFile() override;
    void close();

    bool isReadOnly() const override { return true; }
    QString filename() const override { return m_filename; }
    quint64 count() const override { return static_cast<quint64>(m_gameDbIds.size()); }

    bool loadGame(GameId gameId, GameX& game) override;
    void loadGameMoves(GameId gameId, GameX& game) override;
    int findPosition(GameId index, const BoardX& position) override;

    unsigned int getMoveMapForBoard(const BoardX& board, QMap<Move, MoveData>& moves) override;

private:
    struct CachedMoveStats
    {
        QMap<Move, MoveData> moves;
        unsigned int totalGames = 0;
    };

    QString m_filename;
    _duckdb_database* m_db;
    _duckdb_connection* m_conn;
    QVector<int> m_gameDbIds;
    QHash<int, GameId> m_dbIdToGameId;
    mutable QHash<QString, CachedMoveStats> m_moveCache;
};

#endif // DUCKDBDATABASE_H_INCLUDED
