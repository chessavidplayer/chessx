#ifndef DUCKDBDATABASE_H_INCLUDED
#define DUCKDBDATABASE_H_INCLUDED

#include "database.h"
#include <QHash>
#include <QMap>
#include <QMutex>
#include <QSet>
#include <QVector>

struct _duckdb_database;
struct _duckdb_connection;
struct PatternQuery;

class DuckDbDatabase : public Database
{
    Q_OBJECT
public:
    DuckDbDatabase();
    ~DuckDbDatabase() override;

    bool open(const QString& filename, bool utf8) override;
    bool parseFile() override;
    void close();

    bool isReadOnly() const override { return false; }
    QString filename() const override { return m_filename; }
    quint64 count() const override { return static_cast<quint64>(m_gameDbIds.size()); }

    QString tagValue(GameId gameId, const QString& tag) const override;
    QString tagValue(GameId gameId, TagIndex tag) const override;
    void loadGameHeaders(GameId gameId, GameX& game) const override;
    bool getValidFlag(GameId gameId) const override { return gameId < count(); }

    bool loadGame(GameId gameId, GameX& game) override;
    void loadGameMoves(GameId gameId, GameX& game) override;
    bool replace(GameId gameId, GameX& game) override;
    bool appendGame(const GameX& game) override;
    bool remove(GameId gameId) override;
    bool undelete(GameId gameId) override;
    void startTransaction(bool bStart) override;
    int findPosition(GameId index, const BoardX& position) override;
    void findPosition(const BoardX& position, PositionSearchOptions options, const QList<GameId>& games, QList<MoveId>& output, QMap<Move, MoveData>& stats) override;
    QSet<GameId> searchPattern(const PatternQuery& query, volatile bool& breakFlag);
    bool classifyEco();
    bool compact();

    unsigned int getMoveMapForBoard(const BoardX& board, QMap<Move, MoveData>& moves) override;

private:
    const QHash<QString, QString>& ensureGameHeaders(GameId gameId) const;

    struct CachedMoveStats
    {
        QMap<Move, MoveData> moves;
        unsigned int totalGames = 0;
    };

    QString m_filename;
    bool m_hasEcoColumn = false;
    bool m_inTransaction = false;
    int m_nextInsertId = 1;
    _duckdb_database* m_db;
    _duckdb_connection* m_conn;
    QVector<int> m_gameDbIds;
    QHash<int, GameId> m_dbIdToGameId;
    mutable QMutex m_connMutex;
    mutable QHash<GameId, QHash<QString, QString>> m_headerCache;
    mutable QHash<QString, QSet<int>> m_fenMatchCache;
    mutable QHash<QString, CachedMoveStats> m_moveCache;
};

#endif // DUCKDBDATABASE_H_INCLUDED
