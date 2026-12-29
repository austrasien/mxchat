#include "models.h"

#include <algorithm>

// ---- ChatListModel ------------------------------------------------------------

QVariant ChatListModel::data(const QModelIndex &index, int role) const {
    if (!index.isValid() || index.row() >= m_chats.size())
        return {};
    const ChatEntry &c = m_chats.at(index.row());
    switch (role) {
    case RefRole: return c.ref;
    case TypeRole: return c.type;
    case Qt::DisplayRole:
    case NameRole: return c.name;
    case PreviewRole: return c.preview;
    case PreviewSentRole: return c.previewSent;
    case TimeRole: return c.time;
    case UnreadRole: return c.unread;
    case FavoriteRole: return c.favorite;
    case TagsRole: return QVariant::fromValue(c.tags);
    case MutedRole: return c.muted;
    case ImageRole: return c.image;
    }
    return {};
}

QHash<int, QByteArray> ChatListModel::roleNames() const {
    return {{RefRole, "ref"}, {TypeRole, "type"}, {NameRole, "name"}, {PreviewRole, "preview"},
            {PreviewSentRole, "previewSent"}, {TimeRole, "time"}, {UnreadRole, "unread"},
            {FavoriteRole, "favorite"}, {TagsRole, "tags"}, {MutedRole, "muted"}, {ImageRole, "image"}};
}

namespace {
// Favourites first, as in MessagesX, in the order the user gave them; then the most recent.
void sortChats(QList<ChatEntry> &chats, const QStringList &order) {
    std::stable_sort(chats.begin(), chats.end(), [&order](const ChatEntry &a, const ChatEntry &b) {
        if (a.favorite != b.favorite)
            return a.favorite;
        if (a.favorite) {
            const qsizetype ia = order.indexOf(a.ref), ib = order.indexOf(b.ref);
            if (ia != ib)
                return ia >= 0 && (ib < 0 || ia < ib);
        }
        return a.time > b.time;
    });
}
}  // namespace

void ChatListModel::reset(QList<ChatEntry> chats) {
    sortChats(chats, m_favoriteOrder);
    beginResetModel();
    m_chats = std::move(chats);
    endResetModel();
    emit countChanged();
    emit unreadTotalChanged();
}

QString ChatListModel::nameOf(const QString &ref) const {
    const int i = indexOf(ref);
    return i < 0 ? QString() : m_chats.at(i).name;
}

int ChatListModel::indexOf(const QString &ref) const {
    for (int i = 0; i < m_chats.size(); ++i)
        if (m_chats[i].ref == ref)
            return i;
    return -1;
}

void ChatListModel::setSettings(const QString &ref, const QJsonObject &settings) {
    const int row = indexOf(ref);
    if (row < 0)
        return;
    QList<ChatEntry> chats = m_chats;
    ChatEntry &e = chats[row];
    const bool moved = e.favorite != settings.value("favorite").toBool();
    e.settings = settings;
    e.favorite = settings.value("favorite").toBool();
    e.muted = settings.value("enableNtfs").toString("all") != "all";
    m_chats = chats;
    emit dataChanged(index(row), index(row), {FavoriteRole, MutedRole});
    if (moved)
        resort();
}

void ChatListModel::setTags(const QString &ref, const QList<qint64> &tags) {
    const int row = indexOf(ref);
    if (row < 0 || m_chats[row].tags == tags)
        return;
    m_chats[row].tags = tags;
    emit dataChanged(index(row), index(row), {TagsRole});
}

void ChatListModel::bump(const QString &ref, const ChatEntry &fallback, const Message &last, bool countUnread) {
    int row = indexOf(ref);
    if (row < 0) {
        beginInsertRows({}, 0, 0);
        m_chats.prepend(fallback);
        endInsertRows();
        emit countChanged();
        row = 0;
    }
    ChatEntry &c = m_chats[row];
    c.preview = last.plain().simplified();
    c.previewSent = last.sent;
    c.time = last.time;
    if (countUnread)
        ++c.unread;
    emit dataChanged(index(row), index(row));
    // A favourite keeps the place the user gave it.
    if (c.favorite) {
        if (countUnread)
            emit unreadTotalChanged();
        return;
    }
    // It goes to the top of the rest, below the favourites.
    int top = 0;
    if (!c.favorite)
        while (top < m_chats.size() && m_chats[top].favorite && top != row)
            ++top;
    if (row > top) {
        beginMoveRows({}, row, row, {}, top);
        m_chats.move(row, top);
        endMoveRows();
    }
    if (countUnread)
        emit unreadTotalChanged();
}

void ChatListModel::setUnread(const QString &ref, int unread) {
    const int row = indexOf(ref);
    if (row < 0 || m_chats[row].unread == unread)
        return;
    m_chats[row].unread = unread;
    emit dataChanged(index(row), index(row), {UnreadRole});
    emit unreadTotalChanged();
}

void ChatListModel::setFavoriteOrder(const QStringList &order) {
    if (order == m_favoriteOrder)
        return;
    m_favoriteOrder = order;
    resort();
}

void ChatListModel::resort() {
    QList<ChatEntry> sorted = m_chats;
    sortChats(sorted, m_favoriteOrder);
    emit layoutAboutToBeChanged({}, QAbstractItemModel::VerticalSortHint);
    QModelIndexList from, to;
    for (const QModelIndex &old : persistentIndexList()) {
        from << old;
        const QString ref = m_chats.at(old.row()).ref;
        int row = 0;
        while (row < sorted.size() && sorted.at(row).ref != ref)
            ++row;
        to << index(row, old.column());
    }
    m_chats = std::move(sorted);
    changePersistentIndexList(from, to);
    emit layoutChanged({}, QAbstractItemModel::VerticalSortHint);
}

QStringList ChatListModel::favorites() const {
    QStringList refs;
    for (const ChatEntry &c : m_chats)
        if (c.favorite)
            refs << c.ref;
    return refs;
}

int ChatListModel::unreadTotal() const {
    int total = 0;
    for (const ChatEntry &c : m_chats)
        total += c.unread;
    return total;
}

// ---- MessageModel ---------------------------------------------------------------

QVariant MessageModel::data(const QModelIndex &index, int role) const {
    if (!index.isValid() || index.row() >= m_items.size())
        return {};
    const int row = index.row();
    const Message &m = m_items.at(row);
    switch (role) {
    case ItemIdRole: return m.itemId;
    case Qt::DisplayRole:
    case TextRole: return m.text;
    case SentRole: return m.sent;
    case SenderRole: return m.sender;
    case TimeRole: return m.time;
    case StatusRole: return m.status;
    case EditedRole: return m.edited;
    case ForwardedRole: return m.forwarded;
    case NewDayRole:
        return row == 0 || m_items.at(row - 1).time.toLocalTime().date() != m.time.toLocalTime().date();
    case KindRole: return m.kind;
    case QuoteTextRole: return m.quoteText;
    case QuoteSenderRole: return m.quoteSender;
    case QuoteSentRole: return m.quoteSent;
    case ReactionsRole: return m.reactions;
    case FileNameRole: return m.fileName;
    case FileSizeRole: return m.fileSize;
    case FileStateRole: return m.fileState;
    case FileIdRole: return m.fileId;
    case DeletedRole: return m.deleted;
    case ImageRole: return m.imagePreview;
    case CaptionRole: return m.caption;
    case FormattedRole: return m.formatted;
    case SameAuthorRole: {
        if (row == 0)
            return false;
        const Message &p = m_items.at(row - 1);
        // Consecutive lines by one author, within five minutes, read as one block.
        return p.sent == m.sent && p.sender == m.sender && p.time.secsTo(m.time) < 300
               && p.time.toLocalTime().date() == m.time.toLocalTime().date();
    }
    }
    return {};
}

QHash<int, QByteArray> MessageModel::roleNames() const {
    return {{ItemIdRole, "itemId"}, {TextRole, "text"}, {SentRole, "sent"}, {SenderRole, "sender"},
            {TimeRole, "time"}, {StatusRole, "status"}, {EditedRole, "edited"}, {ForwardedRole, "forwarded"}, {NewDayRole, "newDay"},
            {SameAuthorRole, "sameAuthor"}, {KindRole, "kind"}, {QuoteTextRole, "quoteText"},
            {QuoteSenderRole, "quoteSender"}, {QuoteSentRole, "quoteSent"}, {ReactionsRole, "reactions"},
            {FileNameRole, "fileName"}, {FileSizeRole, "fileSize"}, {FileStateRole, "fileState"},
            {FileIdRole, "fileId"}, {DeletedRole, "deleted"}, {ImageRole, "image"}, {CaptionRole, "caption"},
            {FormattedRole, "formatted"}};
}

void MessageModel::reset(const QList<Message> &items) {
    beginResetModel();
    m_items = items;
    endResetModel();
    emit countChanged();
}

void MessageModel::prepend(const QList<Message> &items) {
    if (items.isEmpty())
        return;
    beginInsertRows({}, 0, int(items.size()) - 1);
    m_items = items + m_items;
    endInsertRows();
    // The first old line may now continue the block before it.
    emit dataChanged(index(int(items.size())), index(int(items.size())));
    emit countChanged();
}

void MessageModel::upsert(const Message &message) {
    for (int i = 0; i < m_items.size(); ++i) {
        if (m_items[i].itemId == message.itemId) {
            m_items[i] = message;
            emit dataChanged(index(i), index(i));
            return;
        }
    }
    // Nearly always the end; one learnt of late goes back to its place.
    int row = int(m_items.size());
    while (row > 0 && m_items[row - 1].itemId > message.itemId)
        --row;
    beginInsertRows({}, row, row);
    m_items.insert(row, message);
    endInsertRows();
    emit countChanged();
    if (row + 1 < m_items.size())
        emit dataChanged(index(row + 1), index(row + 1));
}

bool MessageModel::merge(const QList<Message> &items) {
    QHash<qint64, int> place;
    for (int i = 0; i < items.size(); ++i)
        place.insert(items[i].itemId, i);
    // The lines both have must come in the same order; else, or with none, start afresh.
    int last = -1;
    bool ordered = place.size() == items.size();
    for (const Message &m : std::as_const(m_items)) {
        const int at = place.value(m.itemId, -1);
        if (at < 0)
            continue;
        ordered = ordered && at > last;
        last = at;
    }
    if (last < 0 || !ordered) {
        if (items == m_items)
            return false;
        reset(items);
        return true;
    }
    bool moved = false;
    for (int i = int(m_items.size()) - 1; i >= 0; --i) {
        if (!place.contains(m_items[i].itemId)) {
            beginRemoveRows({}, i, i);
            m_items.removeAt(i);
            endRemoveRows();
            moved = true;
        }
    }
    for (int i = 0; i < items.size(); ++i) {
        if (i < m_items.size() && m_items[i].itemId == items[i].itemId) {
            if (m_items[i] != items[i]) {
                m_items[i] = items[i];
                emit dataChanged(index(i), index(i));
            }
            continue;
        }
        beginInsertRows({}, i, i);
        m_items.insert(i, items[i]);
        endInsertRows();
        moved = true;
    }
    if (moved) {
        // Any line may now open or continue a block or a day.
        emit dataChanged(index(0), index(int(m_items.size()) - 1), {NewDayRole, SameAuthorRole});
        emit countChanged();
    }
    return moved;
}

void MessageModel::settle(qint64 id, const Message &message) {
    int row = -1;
    bool known = false;
    for (int i = 0; i < m_items.size(); ++i) {
        if (m_items[i].itemId == id)
            row = i;
        known = known || m_items[i].itemId == message.itemId;
    }
    const bool fits = row >= 0 && !known && (row == 0 || m_items[row - 1].itemId < message.itemId)
                      && (row + 1 == m_items.size() || m_items[row + 1].itemId > message.itemId);
    if (fits) {
        m_items[row] = message;
        emit dataChanged(index(row), index(row));
        return;
    }
    if (row >= 0)
        remove(id);
    upsert(message);
}

void MessageModel::remove(qint64 itemId) {
    for (int i = 0; i < m_items.size(); ++i) {
        if (m_items[i].itemId == itemId) {
            beginRemoveRows({}, i, i);
            m_items.removeAt(i);
            endRemoveRows();
            emit countChanged();
            // The next line may now start a new block or a new day.
            if (i < m_items.size())
                emit dataChanged(index(i), index(i));
            return;
        }
    }
}

// ---- ChatFilterModel -----------------------------------------------------------------

ChatFilterModel::ChatFilterModel(QObject *parent) : QSortFilterProxyModel(parent) {
    setDynamicSortFilter(true);
    connect(this, &QAbstractItemModel::rowsInserted, this, &ChatFilterModel::countChanged);
    connect(this, &QAbstractItemModel::rowsRemoved, this, &ChatFilterModel::countChanged);
    connect(this, &QAbstractItemModel::modelReset, this, &ChatFilterModel::countChanged);
    connect(this, &QAbstractItemModel::layoutChanged, this, &ChatFilterModel::countChanged);
}

void ChatFilterModel::setFilter(const QString &filter) {
    if (filter == m_filter)
        return;
    beginFilterChange();
    m_filter = filter;
    endFilterChange(QSortFilterProxyModel::Direction::Rows);
    emit countChanged();
}

void ChatFilterModel::setKeep(const QString &ref) {
    if (ref == m_keep)
        return;
    beginFilterChange();
    m_keep = ref;
    endFilterChange(QSortFilterProxyModel::Direction::Rows);
    emit countChanged();
}

QString ChatFilterModel::refAt(int row) const { return data(index(row, 0), ChatListModel::RefRole).toString(); }

int ChatFilterModel::rowOf(const QString &ref) const {
    for (int i = 0; i < rowCount(); ++i)
        if (refAt(i) == ref)
            return i;
    return -1;
}

bool ChatFilterModel::filterAcceptsRow(int sourceRow, const QModelIndex &sourceParent) const {
    const QModelIndex i = sourceModel()->index(sourceRow, 0, sourceParent);
    if (m_filter == "all" || i.data(ChatListModel::RefRole).toString() == m_keep)
        return true;
    const QString type = i.data(ChatListModel::TypeRole).toString();
    if (m_filter == "direct")
        return type == "direct" || type == "local";
    if (m_filter == "group")
        return type == "group";
    if (m_filter == "unread")
        return i.data(ChatListModel::UnreadRole).toInt() > 0;
    // "tag:<id>": one of the user's lists.
    if (m_filter.startsWith("tag:"))
        return i.data(ChatListModel::TagsRole).value<QList<qint64>>().contains(m_filter.mid(4).toLongLong());
    return true;
}

// ---- SwitcherModel -----------------------------------------------------------------

namespace {

QString fold(const QString &text) {
    // Accents aside: "Chloé" matches "chloe".
    QString out;
    for (const QChar c : text.normalized(QString::NormalizationForm_D))
        if (c.category() != QChar::Mark_NonSpacing)
            out += c.toCaseFolded();
    return out;
}

}  // namespace

SwitcherModel::SwitcherModel(QObject *parent) : QSortFilterProxyModel(parent) {
    setDynamicSortFilter(true);
    connect(this, &QAbstractItemModel::rowsInserted, this, &SwitcherModel::countChanged);
    connect(this, &QAbstractItemModel::rowsRemoved, this, &SwitcherModel::countChanged);
    connect(this, &QAbstractItemModel::modelReset, this, &SwitcherModel::countChanged);
    connect(this, &QAbstractItemModel::layoutChanged, this, &SwitcherModel::countChanged);
}

void SwitcherModel::setQuery(const QString &query) {
    if (query == m_query)
        return;
    m_query = query;
    beginFilterChange();
    endFilterChange(QSortFilterProxyModel::Direction::Rows);
    // With a query the best match comes first; without one, the chats keep
    // the list's own order, most recent first.
    sort(m_query.trimmed().isEmpty() ? -1 : 0);
    emit queryChanged();
    emit countChanged();
}

QString SwitcherModel::refAt(int row) const {
    return data(index(row, 0), ChatListModel::RefRole).toString();
}

int SwitcherModel::score(const QString &query, const QString &name) {
    const QString q = fold(query.trimmed());
    const QString n = fold(name);
    if (q.isEmpty())
        return 0;
    if (n.startsWith(q))
        return 1000 - int(n.size());
    if (const qsizetype at = n.indexOf(q); at >= 0)
        return 800 - int(at);
    // Letters in order, with a bonus for each that starts a word.
    int score = 0;
    qsizetype from = 0;
    for (const QChar c : q) {
        if (c.isSpace())
            continue;
        const qsizetype at = n.indexOf(c, from);
        if (at < 0)
            return -1;
        score += (at == 0 || !n[at - 1].isLetterOrNumber()) ? 10 : 1;
        score -= int(at - from);
        from = at + 1;
    }
    return 400 + score;
}

bool SwitcherModel::filterAcceptsRow(int sourceRow, const QModelIndex &sourceParent) const {
    if (m_query.trimmed().isEmpty())
        return true;
    const QString name = sourceModel()->index(sourceRow, 0, sourceParent).data(ChatListModel::NameRole).toString();
    return score(m_query, name) >= 0;
}

bool SwitcherModel::lessThan(const QModelIndex &left, const QModelIndex &right) const {
    // Sorted descending by score: Qt sorts ascending, so compare the other way.
    const int a = score(m_query, left.data(ChatListModel::NameRole).toString());
    const int b = score(m_query, right.data(ChatListModel::NameRole).toString());
    if (a != b)
        return a > b;
    return left.row() < right.row();
}
