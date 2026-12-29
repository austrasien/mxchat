#pragma once

#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QLockFile>
#include <QObject>
#include <QSet>
#include <QStringList>
#include <QTimer>
#include <QDesktopServices>
#include <QUrl>

#include <functional>
#include <memory>

#include "chatdata.h"
#include "models.h"

class Core;
class CoreClient;
class FilePicker;
class Calls;
class QProcess;

class Backend;

// What every window has in common: the one session with the phone, the chats and
// their cached messages, the agents, the call.
struct Shared {
    Shared();
    ~Shared();

    QList<Backend *> views;      // the first window's comes first
    Backend *lastActive = nullptr;
    Backend *pickerView = nullptr;  // the view that asked for files

    std::shared_ptr<Core> core;
    CoreClient *client = nullptr;
    QString dataDir;
    std::unique_ptr<QLockFile> lock;
    QString state = "starting";
    QString error;
    QString invitation;
    QString sessionCode;
    QString hostName;
    int knownHost = -1;
    int rhId = -1;
    qint64 userId = -1;
    bool hostStarted = false;
    bool stopped = false;
    ChatListModel chats;
    qint64 nextPending = kPendingBase;
    QHash<QString, qint64> repliesBack;  // given back to a chat that was not open
    QVariantList tags;
    std::unique_ptr<Calls> calls;
    QSet<QString> agents;
    QSet<QString> busy;
    QSet<QString> following;
    bool agentPending = false;
    QSet<QString> waiting;       // agents asked by a click, for the answer's notice
    QSet<QString> irlWaiting;    // asked with the room's microphone started for them
    QSet<QString> irlFollowing;  // following the meeting in the room
    QString agentRef;
    QTimer agentAnswer;
    QString ecoute;
    QString irlMark;
    QByteArray followedCall;
    QTimer callWatch;
    bool notify = false;
    std::function<void(const QUrl &)> open = [](const QUrl &url) { QDesktopServices::openUrl(url); };
    QHash<uint, QString> notified;  // notification id → chat
    FilePicker *picker = nullptr;
    QString storePath;
    QSet<qint64> openWhenReceived;
    QHash<QString, QList<Message>> cache;
    QStringList cacheOrder;  // least recently kept first
    QHash<QString, qint64> readAt;  // when the phone last gave each chat, in ms
    QTimer reconnect;
    QTimer hostAnswer;  // how long the core has to come up with a new code
    int hostTries = 0;
    bool locked = false;  // the screen
    bool paused = false;  // the phone let go until it is unlocked
    QHash<QString, qint64> busySeen;  // the newest sign of each agent, by its message's id
    QTimer ping;
    QTimer silence;
    bool pinging = false;
    bool answering = true;
};

// The app's state as one window sees it: the session with the phone and the
// chats, shared by all the windows, and the chat this one has open. The first
// one made runs the session; addView makes the others.
// Every chat once opened stays cached, so switching back to it shows its
// messages at once while a fresh copy loads behind them.
class Backend : public QObject {
    Q_OBJECT
    // starting, error, pairing (a new phone scans), waiting (the known phone
    // scans), verifying (codes shown), connected, disconnected.
    Q_PROPERTY(QString state READ state NOTIFY stateChanged)
    Q_PROPERTY(QString errorText READ errorText NOTIFY stateChanged)
    Q_PROPERTY(QString invitation READ invitation NOTIFY stateChanged)
    Q_PROPERTY(QString sessionCode READ sessionCode NOTIFY stateChanged)
    Q_PROPERTY(QString hostName READ hostName NOTIFY stateChanged)
    // False while connected to a phone that answers nothing: a phone cut from the
    // network ends no connection, so the core goes on calling it connected.
    Q_PROPERTY(bool answering READ answering NOTIFY stateChanged)
    Q_PROPERTY(QObject *chats READ chats CONSTANT)
    Q_PROPERTY(QObject *messages READ messages CONSTANT)
    Q_PROPERTY(QObject *switcher READ switcher CONSTANT)
    // The chats the left pane shows, after the filter.
    Q_PROPERTY(QObject *visibleChats READ visibleChats CONSTANT)
    // Every chat, the latest message first, favourites or not.
    Q_PROPERTY(QObject *recentChats READ recentChats CONSTANT)
    // all, direct (contacts and notes), group, unread
    Q_PROPERTY(QString filter READ filter WRITE setFilter NOTIFY filterChanged)
    // The user's lists (SimpleX chat tags): [{id, text, emoji}], and those of the open chat.
    Q_PROPERTY(QVariantList tags READ tags NOTIFY tagsChanged)
    // The call going on, or ringing (Calls).
    Q_PROPERTY(QObject *call READ call CONSTANT)
    Q_PROPERTY(QVariantList members READ members NOTIFY membersChanged)
    Q_PROPERTY(QVariantList searchResults READ searchResults NOTIFY searchChanged)
    Q_PROPERTY(bool currentFavorite READ currentFavorite NOTIFY currentSettingsChanged)
    Q_PROPERTY(bool currentMuted READ currentMuted NOTIFY currentSettingsChanged)
    Q_PROPERTY(QVariantList currentTags READ currentTags NOTIFY tagsChanged)
    Q_PROPERTY(bool loadingOlder READ loadingOlder NOTIFY loadingChanged)
    // The message being answered, shown above the field; 0 when none.
    Q_PROPERTY(qint64 replyId READ replyId NOTIFY replyChanged)
    Q_PROPERTY(QString replyText READ replyText NOTIFY replyChanged)
    Q_PROPERTY(QString replyAuthor READ replyAuthor NOTIFY replyChanged)
    // The message being edited; 0 when none.
    Q_PROPERTY(qint64 editId READ editId NOTIFY replyChanged)
    // The chats Ctrl+1 … Ctrl+0 open, shown with I … X: the first ten in the
    // pane, notes aside.
    Q_PROPERTY(QStringList numbered READ numbered NOTIFY numberedChanged)
    // MessagesX agents: contacts that ever sent a "⚙️ MX-E" message.
    Q_PROPERTY(QStringList agents READ agents NOTIFY agentsChanged)
    Q_PROPERTY(QStringList busyAgents READ busyAgents NOTIFY agentsChanged)
    // Agents that follow the call (or the meeting in the room) right now.
    Q_PROPERTY(QStringList followingAgents READ followingAgents NOTIFY agentsChanged)
    Q_PROPERTY(bool agentCallPending READ agentCallPending NOTIFY agentsChanged)
    // Where the window keeps its own choices (the folded list).
    Q_PROPERTY(QUrl settingsFile READ settingsFile CONSTANT)
    Q_PROPERTY(QString currentRef READ currentRef NOTIFY currentChanged)
    Q_PROPERTY(QString currentName READ currentName NOTIFY currentChanged)
    Q_PROPERTY(QString currentType READ currentType NOTIFY currentChanged)
    // The open chat's row in the left pane (after the filter).
    Q_PROPERTY(int currentIndex READ currentIndex NOTIFY currentChanged)
    Q_PROPERTY(bool loading READ loading NOTIFY loadingChanged)
    // The app's first window; only it remembers the folded list.
    Q_PROPERTY(bool firstWindow READ isFirst CONSTANT)
    Q_PROPERTY(bool windowActive READ windowActive WRITE setWindowActive NOTIFY windowActiveChanged)

public:
    // dataDir holds this app's own SimpleX database: its pairing with the
    // phone, never the SimpleX desktop app's data.
    Backend(std::shared_ptr<Core> core, QString dataDir, QObject *parent = nullptr);
    ~Backend() override;

    // Another window's view of the same session. It lives as long as this one:
    // a closed window's view waits for the next window, so that what it asked
    // of the phone still has where to land.
    Backend *addView();
    // A locked screen lets the phone go, since the session reads every chat; a call
    // going on is finished first. Unlocked, there is a new code for the phone.
    void setLocked(bool locked);
    // Unlinks the phone from this computer, for one that forgot it: the next code links anew.
    Q_INVOKABLE void forgetPhone();
    // How long a new code may take, and the wait before trying again.
    void setHostWatch(int limitMs, int retryMs);
    bool isFirst() const { return m_root == this; }
    // Whether its window is on screen.
    bool windowOpen() const { return m_windowOpen; }
    void setWindowOpen(bool open);
    // A line of the log on memory and processor.
    void logHealth() const;
    // Asks for a window of its own for a chat (the open one by default).
    Q_INVOKABLE void openWindow(const QString &ref = {});
    // The same, for the window the user was in last (the app started again).
    void openWindowFromFront() { front()->openWindow(); }

    QString state() const { return m_state; }
    QString errorText() const { return m_error; }
    QString invitation() const { return m_invitation; }
    QString sessionCode() const { return m_sessionCode; }
    QString hostName() const { return m_hostName; }
    bool answering() const { return m_answering; }
    // How often the phone is asked for a sign of life, and how long it has to give it.
    void setPhoneWatch(int everyMs, int limitMs);
    QObject *chats() { return &m_chats; }
    QObject *messages() { return &m_messages; }
    QObject *switcher() { return &m_switcher; }
    QObject *visibleChats() { return &m_visible; }
    QObject *recentChats() { return &m_recent; }
    QString filter() const { return m_visible.filter(); }
    void setFilter(const QString &filter);
    bool loadingOlder() const { return m_loadingOlder; }
    qint64 replyId() const { return m_replyId; }
    QString replyText() const { return m_replyText; }
    QString replyAuthor() const { return m_replyAuthor; }
    qint64 editId() const { return m_editId; }
    QStringList numbered() const { return m_numbered; }
    QStringList agents() const { return QStringList(m_agents.begin(), m_agents.end()); }
    QStringList busyAgents() const { return QStringList(m_busy.begin(), m_busy.end()); }
    QStringList followingAgents() const { return QStringList(m_following.begin(), m_following.end()); }
    bool agentCallPending() const { return m_agentPending; }
    QUrl settingsFile() const { return QUrl::fromLocalFile(m_dataDir + "/window.ini"); }
    // The portal picker in the app, a fake in tests; the Backend doesn't own it.
    void setFilePicker(FilePicker *picker);
    QVariantList tags() const { return m_tags; }
    QObject *call() const;
    QVariantList searchResults() const { return m_searchResults; }
    QVariantList members() const { return m_members; }
    bool currentFavorite() const;
    bool currentMuted() const;
    Calls *calls() const { return m_calls.get(); }
    // Calls the open chat's contact: "audio" or "video".
    Q_INVOKABLE void startCall(const QString &media);
    // The open chat's settings: first in the list, and its notifications.
    Q_INVOKABLE void toggleFavorite();
    // Marks the open chat unread, here and on the phone, to come back to it.
    Q_INVOKABLE void markUnread();
    // The open group's members, asked of the phone: [{name, fullName, role, contactRef}].
    Q_INVOKABLE void loadMembers();
    // Sends a copy of a message of the open chat to another chat, marked as forwarded.
    Q_INVOKABLE void forward(qint64 itemId, const QString &toRef);
    Q_INVOKABLE void toggleMute();
    // Searching the open chat, on the phone: results as [{itemId, text, sent, sender, time}].
    Q_INVOKABLE void search(const QString &query);
    // Brings a message into the loaded history, older pages first if needed, then
    // asks the view to show it (jumpReady).
    Q_INVOKABLE void jumpTo(qint64 itemId);
    QVariantList currentTags() const;
    // Puts the open chat in a list, or takes it out.
    Q_INVOKABLE void setChatTag(qint64 tagId, bool on);
    // A new list, with the open chat in it.
    Q_INVOKABLE void createTag(const QString &text);
    // The script that sends the room's microphone to the agents
    // (~/.local/bin/ecoute-reunion); tests point it elsewhere.
    // The capture script and the mark it leaves while the room's microphone runs.
    void setEcouteCommand(const QString &path, const QString &irlMark = {}) { m_ecoute = path; m_irlMark = irlMark; }
    // Desktop notifications for messages that arrive out of sight.
    void setNotifications(bool on) { m_notify = on; }
    // How a received file opens (the desktop's default app); the tests watch instead.
    void setOpener(std::function<void(const QUrl &)> open) { m_open = std::move(open); }
    QString currentRef() const { return m_currentRef; }
    QString currentName() const;
    QString currentType() const;
    int currentIndex() const { return m_visible.rowOf(m_currentRef); }
    bool loading() const { return m_loading; }
    bool windowActive() const { return m_windowActive; }
    void setWindowActive(bool active);

    ChatListModel &chatList() { return m_chats; }
    MessageModel &messageList() { return m_messages; }

    // Opens the database and offers the phone a session.
    Q_INVOKABLE void start();
    Q_INVOKABLE void selectRef(const QString &ref);
    Q_INVOKABLE void selectIndex(int index);
    // step +1 is the chat below, -1 the one above; it wraps around.
    Q_INVOKABLE void nextChat(int step);
    // The next chat with unread messages after the open one; false if none.
    Q_INVOKABLE bool nextUnread();
    // Sends text to the open chat; false if there is nothing to send to.
    Q_INVOKABLE bool send(const QString &text);
    // The next filter: all, contacts, groups, unread.
    Q_INVOKABLE void cycleFilter();
    // Loads the page of messages before the oldest one shown.
    Q_INVOKABLE void loadOlder();
    Q_INVOKABLE void replyTo(qint64 itemId);
    Q_INVOKABLE void startEdit(qint64 itemId);
    Q_INVOKABLE void cancelCompose();
    // Adds the emoji to the message, or takes it away if it is already ours.
    Q_INVOKABLE void react(qint64 itemId, const QString &emoji);
    // Deletes for everyone when it is ours and still can be, else only here.
    Q_INVOKABLE void deleteMessage(qint64 itemId);
    Q_INVOKABLE void copyText(const QString &text);
    // The text of a message in the open chat, for copying or editing.
    Q_INVOKABLE QString messageText(qint64 itemId) const;
    // A message of the open chat by row: itemId, sent, kind, fileName.
    Q_INVOKABLE QVariantMap messageAt(int row) const;
    // The row of the first message that was unread when the chat was opened, or -1.
    Q_INVOKABLE int firstUnreadRow() const;
    // Moves a favourite up (negative) or down (positive) among the favourites:
    // the numbers I, II… follow. Kept on this computer.
    Q_INVOKABLE void moveFavorite(const QString &ref, int delta);
    // Ctrl+1 … Ctrl+0: n from 1 to 10.
    Q_INVOKABLE void openNumbered(int n);
    // The "join my call" button: the open agent starts or stops following the
    // call, or the meeting in the room through this computer's microphone.
    Q_INVOKABLE void toggleAgentCall();
    Q_INVOKABLE void chooseFiles();
    // Sends local files (paths or file:// URLs) to the open chat.
    Q_INVOKABLE void sendFiles(const QStringList &paths);
    // Sends what the clipboard holds if it is an image or files; false when it
    // is text, which the field pastes itself.
    Q_INVOKABLE bool pasteSpecial();
    // Opens a message's file, receiving it from the phone first if needed.
    Q_INVOKABLE void openFile(qint64 itemId);
    // Offers the phone a new session (a fresh QR code) after a disconnect.
    Q_INVOKABLE void reconnect();
    // Ends the session with the phone; called when the app quits.
    void stop();

signals:
    void stateChanged();
    void currentChanged();
    void loadingChanged();
    void windowActiveChanged();
    // A message for ref didn't go out (or the edit of editId); the window puts the text back.
    void sendFailed(const QString &ref, qint64 editId, const QString &text, const QString &error);
    // The phone's copy of the open chat brought or took lines since it was shown.
    void chatRefreshed();
    void filterChanged();
    void replyChanged();
    // Older messages went in at the top: the view keeps its place.
    void olderLoaded(int count);
    // Something the user asked for didn't work; the window shows it.
    void notice(const QString &text);
    void numberedChanged();
    // A notification was clicked: the window comes forward on its chat.
    void raiseRequested();
    void windowRequested(const QString &ref);
    void agentsChanged();
    void tagsChanged();
    void searchChanged();
    void membersChanged();
    void currentSettingsChanged();
    void jumpReady(int row);

private slots:
    void onNotificationAction(uint id, const QString &action);

private:
    explicit Backend(Backend *root);

    void setState(const QString &state, const QString &error = {});
    void startHost(const QJsonObject &hostList);
    void onEvent(const QJsonObject &event);
    void onConnected(int rhId, const QString &name);
    void ping();
    void setAnswering(bool answering);
    // The session is over: whatever still waits for the phone gets an error.
    void leavePhone();
    // No code for the phone to scan: tries again twice, then says why.
    void hostFailed(const QString &error);
    void pauseWhenFree();
    void loadChats();
    // later: a chat nobody is waiting for, after everything the user asks.
    void fetchChat(const QString &ref, bool later = false);
    void dropPending(const QString &ref, qint64 id);
    void addMissing(const QString &ref, const Message &m);
    void catchUp();
    // Whether the open chat is worth asking the phone for again.
    bool stale() const;
    void markRead(const QString &ref);
    void addItems(const QJsonArray &items, bool fromEvent);
    void updateItem(const QJsonObject &chatInfo, const QJsonObject &chatItem);
    void removeItem(const QJsonObject &chatInfo, const QJsonObject &chatItem);
    void remote(const QString &command, std::function<void(const QJsonObject &)> reply = {}, bool later = false);
    void setLoading(bool loading);
    const Message *findMessage(qint64 itemId) const;
    void applyItem(const QString &ref, const Message &m);
    void refreshNumbered();
    QByteArray localCallId() const;
    void checkFollowedCall();
    void handleMx(const QString &ref, const QJsonObject &chatItem, bool fresh);
    void stopIrl();
    void notifyMessage(const QString &ref, const QJsonObject &chatInfo, const Message &m);
    void sendMx(const QString &ref, const QJsonObject &payload);
    void runEcoute(const QStringList &args, std::function<void(bool)> done = {});
    void saveAgents();
    void sendStoredFile(const QString &ref, const QString &localPath, const QJsonObject &fileSource, qint64 quoted);
    // What was not sent answered this message: the answer is open again.
    void giveReplyBack(const QString &ref, qint64 quoted);
    QString localFilePath(const Message &m) const;
    void fetchRemoteFile(const Message &m, bool open);

    bool showing(const QString &ref) const { return m_currentRef == ref; }
    // The windows' views, this one included, that have ref open.
    QList<Backend *> viewsOf(const QString &ref) const;
    // The view of the window the user is in, or was in last.
    Backend *front() const;
    // Says something in this view's window, or in another once it is closed.
    void tell(const QString &text);
    void watchChats();
    void setChatSettings(const QJsonObject &settings);
    void readTags(const QJsonArray &userTags);
    // Keeps a chat's lines for when it is opened again; past 30 chats, the one kept longest ago goes.
    void remember(const QString &ref, const QList<Message> &items);

    // One for all the windows' views; the names below are its members.
    std::shared_ptr<Shared> m_shared;
    Backend *m_root;

    std::shared_ptr<Core> &m_core = m_shared->core;
    CoreClient *&m_client = m_shared->client;
    QString &m_dataDir = m_shared->dataDir;
    std::unique_ptr<QLockFile> &m_lock = m_shared->lock;
    QString &m_state = m_shared->state;
    QString &m_error = m_shared->error;
    QString &m_invitation = m_shared->invitation;
    QString &m_sessionCode = m_shared->sessionCode;
    QString &m_hostName = m_shared->hostName;
    int &m_knownHost = m_shared->knownHost;
    int &m_rhId = m_shared->rhId;
    qint64 &m_userId = m_shared->userId;
    bool &m_hostStarted = m_shared->hostStarted;
    bool &m_stopped = m_shared->stopped;
    ChatListModel &m_chats = m_shared->chats;
    qint64 &m_nextPending = m_shared->nextPending;
    QHash<QString, qint64> &m_repliesBack = m_shared->repliesBack;
    QVariantList &m_tags = m_shared->tags;
    std::unique_ptr<Calls> &m_calls = m_shared->calls;
    QSet<QString> &m_agents = m_shared->agents;
    QSet<QString> &m_busy = m_shared->busy;
    QSet<QString> &m_following = m_shared->following;
    bool &m_agentPending = m_shared->agentPending;
    QSet<QString> &m_waiting = m_shared->waiting;
    QSet<QString> &m_irlWaiting = m_shared->irlWaiting;
    QSet<QString> &m_irlFollowing = m_shared->irlFollowing;
    QString &m_agentRef = m_shared->agentRef;
    QTimer &m_agentAnswer = m_shared->agentAnswer;
    QString &m_ecoute = m_shared->ecoute;
    QString &m_irlMark = m_shared->irlMark;
    bool &m_notify = m_shared->notify;
    std::function<void(const QUrl &)> &m_open = m_shared->open;
    QHash<uint, QString> &m_notified = m_shared->notified;
    FilePicker *&m_picker = m_shared->picker;
    QString &m_storePath = m_shared->storePath;
    QSet<qint64> &m_openWhenReceived = m_shared->openWhenReceived;
    QHash<QString, QList<Message>> &m_cache = m_shared->cache;
    QStringList &m_cacheOrder = m_shared->cacheOrder;
    QTimer &m_reconnect = m_shared->reconnect;
    QTimer &m_ping = m_shared->ping;
    QTimer &m_silence = m_shared->silence;
    bool &m_pinging = m_shared->pinging;
    bool &m_answering = m_shared->answering;

    // This window's own.
    bool m_windowOpen = true;
    MessageModel m_messages;
    SwitcherModel m_switcher;
    ChatFilterModel m_visible;
    QSortFilterProxyModel m_recent;
    bool m_loadingOlder = false;
    QSet<QString> m_exhausted;
    qint64 m_replyId = 0;
    QString m_replyText;
    QString m_replyAuthor;
    qint64 m_editId = 0;
    QStringList m_numbered;
    QVariantList m_searchResults;
    QVariantList m_members;
    QHash<QString, int> m_unreadOnOpen;  // unread count of a chat when it was opened
    QString m_searchQuery;
    qint64 m_jumpTo = 0;
    int m_jumpPages = 0;
    QString m_currentRef;
    bool m_loading = false;
    bool m_windowActive = true;
};
