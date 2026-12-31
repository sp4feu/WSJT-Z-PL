#ifndef DX_CLUSTER_WINDOW_HPP
#define DX_CLUSTER_WINDOW_HPP

#include <QWidget>
#include <QString>
#include <QVector>

class QComboBox;
class QLabel;
class QPushButton;
class QTableWidget;
class QTimer;
class QNetworkAccessManager;
class QNetworkReply;
class QCloseEvent;
class QTcpSocket;

class DxClusterWindow
  : public QWidget
{
  Q_OBJECT

public:
  explicit DxClusterWindow (QWidget * parent = nullptr);

  void setServerHost (QString const& host);
  QString serverHost () const;
  int serverPort () const;
  void setLoginCall (QString const& call);

  void setModeFilters (bool cw, bool phone, bool digi);
  bool cwFilter () const;
  bool phoneFilter () const;
  bool digiFilter () const;

  void start ();
  void stop ();

Q_SIGNALS:
  void spotActivated (double frequency_khz);
  void closedByUser ();
  void serverChanged (QString const& host);
  void filtersChanged ();

protected:
  void closeEvent (QCloseEvent * event) override;

private:
  enum class SpotMode
  {
    Cw,
    Phone,
    Digi,
    Unknown
  };

  enum class ServerKind
  {
    Summit,
    Telnet
  };

  struct Server
  {
    QString name;
    QString host;
    int port;
    ServerKind kind;
  };

  struct Spot
  {
    QString time;
    double frequency_khz {0.0};
    QString call;
    QString comment;
    QString spotter;
    SpotMode mode {SpotMode::Unknown};
  };

  void refresh ();
  void handleReply (QNetworkReply * reply);
  void connectTelnet ();
  void handleTelnetData ();
  void handleTelnetLine (QString const& line);
  void addSpot (Spot spot);
  void setStatus (QString const& text);
  void applyFilters ();
  void updateFilterButtons ();
  Server currentServer () const;
  void closeConnections ();
  static SpotMode classifySpot (double frequency_khz, QString const& comment);
  bool spotVisible (Spot const& spot) const;

  QComboBox * m_serverCombo {nullptr};
  QLabel * m_endpointLabel {nullptr};
  QLabel * m_statusLabel {nullptr};
  QPushButton * m_cwButton {nullptr};
  QPushButton * m_phoneButton {nullptr};
  QPushButton * m_digiButton {nullptr};
  QTableWidget * m_table {nullptr};
  QTimer * m_timer {nullptr};
  QNetworkAccessManager * m_network {nullptr};
  QNetworkReply * m_reply {nullptr};
  QTcpSocket * m_socket {nullptr};
  QByteArray m_telnetBuffer;
  QString m_loginCall;
  bool m_telnetLoggedIn {false};
  bool m_telnetLoginSent {false};
  QVector<Server> m_servers;
  QVector<Spot> m_spots;
  bool m_running {false};
  bool m_showCw {false};
  bool m_showPhone {false};
  bool m_showDigi {true};
};

#endif
