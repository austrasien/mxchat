#pragma once

#include <QAbstractListModel>
#include <QSortFilterProxyModel>

#include "chatdata.h"

// The chats, most recent first, as the left pane shows them.
class ChatListModel : public QAbstractListModel {
    Q_OBJECT
    Q_PROPERTY(int count READ rowCount NOTIFY countChanged)
    Q_PROPERTY(int unreadTotal READ unreadTotal NOTIFY unreadTotalChanged)

public:
    enum Role { RefRole = Qt::UserRole + 1, TypeRole, NameRole, PreviewRole, PreviewSentRole, TimeRole, UnreadRole,
                FavoriteRole, TagsRole, MutedRole, ImageRole };

    using QAbstractListModel::QAbstractListModel;

    int rowCount(const QModelIndex &parent = {}) const override { return parent.isValid() ? 0 : int(m_chats.size()); }
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    void reset(QList<ChatEntry> chats);
    int indexOf(const QString &ref) const;
    QString nameOf(const QString &ref) const;
    const ChatEntry &at(int row) const { return m_chats.at(row); }
    // A new message in ref: its preview and time change, and it moves to the top.
    void bump(const QString &ref, const ChatEntry &fallback, const Message &last, bool countUnread);
    void setUnread(const QString &ref, int unread);
    void setTags(const QString &ref, const QList<qint64> &tags);
    // New settings for a chat; a favourite moves up, as the list sorts them first.
    void setSettings(const QString &ref, const QJsonObject &settings);
    int unreadTotal() const;
    // The order the user gave the favourites; those it does not name follow, newest first.
    void setFavoriteOrder(const QStringList &order);
    // The favourites as they stand, top first.
    QStringList favorites() const;

signals:
    void countChanged();
    void unreadTotalChanged();

private:
    // Sorts in place, telling views the rows moved rather than that all changed.
    void resort();
    QList<ChatEntry> m_chats;
    QStringList m_favoriteOrder;
};

// The open conversation, oldest first.
class MessageModel : public QAbstractListModel {
    Q_OBJECT
    Q_PROPERTY(int count READ rowCount NOTIFY countChanged)

public:
    enum Role { ItemIdRole = Qt::UserRole + 1, TextRole, SentRole, SenderRole, TimeRole, StatusRole, EditedRole, ForwardedRole,
                NewDayRole, SameAuthorRole, KindRole, QuoteTextRole, QuoteSenderRole, QuoteSentRole, ReactionsRole,
                FileNameRole, FileSizeRole, FileStateRole, FileIdRole, DeletedRole, ImageRole, CaptionRole, FormattedRole };

    using QAbstractListModel::QAbstractListModel;

    int rowCount(const QModelIndex &parent = {}) const override { return parent.isValid() ? 0 : int(m_items.size()); }
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    void reset(const QList<Message> &items);
    // Older messages, loaded on scrolling up, go before the others.
    void prepend(const QList<Message> &items);
    // Adds a message at the end, or replaces the one with the same id.
    void upsert(const Message &message);
    // Becomes items, touching only the lines that differ, so the view stays where
    // it is. False when nothing came or went.
    bool merge(const QList<Message> &items);
    // The message on its way under id is now this one; it takes its place.
    void settle(qint64 id, const Message &message);
    void remove(qint64 itemId);
    const QList<Message> &items() const { return m_items; }

signals:
    void countChanged();

private:
    QList<Message> m_items;
};

// The chats the left pane shows: all of them, contacts, groups, or those
// with unread messages (the open chat always stays).
class ChatFilterModel : public QSortFilterProxyModel {
    Q_OBJECT
    Q_PROPERTY(int count READ rowCount NOTIFY countChanged)

public:
    explicit ChatFilterModel(QObject *parent = nullptr);
    int rowCount(const QModelIndex &parent = {}) const override { return QSortFilterProxyModel::rowCount(parent); }

    QString filter() const { return m_filter; }
    void setFilter(const QString &filter);
    void setKeep(const QString &ref);
    QString refAt(int row) const;
    int rowOf(const QString &ref) const;

signals:
    void countChanged();

protected:
    bool filterAcceptsRow(int sourceRow, const QModelIndex &sourceParent) const override;

private:
    QString m_filter = "all";
    QString m_keep;
};

// The chats that match what is typed in the switcher, best match first.
class SwitcherModel : public QSortFilterProxyModel {
    Q_OBJECT
    Q_PROPERTY(QString query READ query WRITE setQuery NOTIFY queryChanged)
    Q_PROPERTY(int count READ rowCount NOTIFY countChanged)

public:
    explicit SwitcherModel(QObject *parent = nullptr);

    QString query() const { return m_query; }
    void setQuery(const QString &query);
    int rowCount(const QModelIndex &parent = {}) const override { return QSortFilterProxyModel::rowCount(parent); }
    // The chat ref of a row, for the switcher to open.
    Q_INVOKABLE QString refAt(int row) const;

    // How well query matches name: its letters in order, case and accents
    // aside; higher is better, -1 is no match.
    static int score(const QString &query, const QString &name);

signals:
    void queryChanged();
    void countChanged();

protected:
    bool filterAcceptsRow(int sourceRow, const QModelIndex &sourceParent) const override;
    bool lessThan(const QModelIndex &left, const QModelIndex &right) const override;

private:
    QString m_query;
};
