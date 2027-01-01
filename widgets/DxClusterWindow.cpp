#include "DxClusterWindow.hpp"

#include <QAbstractItemView>
#include <QCloseEvent>
#include <QComboBox>
#include <QHeaderView>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QLabel>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPushButton>
#include <QRegularExpression>
#include <QAbstractSocket>
#include <QTcpSocket>
#include <QTableWidget>
#include <QTableWidgetItem>
#include <QTimer>
#include <QUrl>
#include <QUrlQuery>
#include <QVBoxLayout>

namespace
{
bool hasToken (QString const& text, QString const& token)
{
  QRegularExpression const pattern {
      QStringLiteral ("(?:^|[^A-Z0-9])") + token + QStringLiteral ("(?:$|[^A-Z0-9])")
    };
  return pattern.match (text).hasMatch ();
}

bool nearFrequency (double frequency_khz, double center_khz, double width_khz)
{
  return qAbs (frequency_khz - center_khz) <= width_khz;
}

QString filterStyle (bool checked)
{
  if (checked)
    {
      return QStringLiteral (
          "QPushButton { background-color: #00e000; color: #000000; border: 1px solid #00a000;"
          " font-weight: bold; padding: 2px 10px; }");
    }
  return QStringLiteral (
      "QPushButton { background-color: #e6e6e6; color: #000000; border: 1px solid #b0b0b0;"
      " padding: 2px 10px; }");
}
}

DxClusterWindow::DxClusterWindow (QWidget * parent)
  : QWidget (parent, Qt::Window)
{
  setObjectName (QStringLiteral ("DxClusterWindow"));
  setWindowTitle (tr ("DX Cluster"));
  resize (780, 460);

  // Only hosts that answered with spots during the pre-add check are listed.
  // DX Summit stays first, so a fresh popup opens that server.
  m_servers = {
      {QStringLiteral ("DX Summit"), QStringLiteral ("www.dxsummit.fi"), 443, ServerKind::Summit},
      {QStringLiteral ("DX Summit"), QStringLiteral ("dxsummit.fi"), 443, ServerKind::Summit},
      {QStringLiteral ("DX Summit"), QStringLiteral ("new.dxsummit.fi"), 443, ServerKind::Summit},
      {QStringLiteral ("SR4DXC"), QStringLiteral ("dxcluster.pl"), 7300, ServerKind::Telnet},
      {QStringLiteral ("SR4DXC"), QStringLiteral ("dx.jestok.com"), 7300, ServerKind::Telnet},
      {QStringLiteral ("AE5E"), QStringLiteral ("dxspots.com"), 7300, ServerKind::Telnet},
    };

  m_serverCombo = new QComboBox {this};
  for (Server const& server : m_servers)
    {
      m_serverCombo->addItem (
          QStringLiteral ("%1 — %2:%3").arg (server.name, server.host).arg (server.port),
          server.host);
    }

  m_endpointLabel = new QLabel {this};
  m_statusLabel = new QLabel {this};
  m_statusLabel->setWordWrap (true);

  auto * refresh_button = new QPushButton {tr ("Refresh"), this};
  connect (refresh_button, &QPushButton::clicked, this, [this] { refresh (); });

  auto * server_row = new QHBoxLayout;
  server_row->addWidget (new QLabel {tr ("Server"), this});
  server_row->addWidget (m_serverCombo, 1);
  server_row->addWidget (refresh_button);

  m_cwButton = new QPushButton {tr ("CW"), this};
  m_phoneButton = new QPushButton {tr ("Phone"), this};
  m_digiButton = new QPushButton {tr ("Digi"), this};
  for (QPushButton * button : {m_cwButton, m_phoneButton, m_digiButton})
    {
      button->setCheckable (true);
      button->setFocusPolicy (Qt::NoFocus);
    }
  // Digital spots are the default, because this program is used for FT8 and FT4.
  m_cwButton->setChecked (m_showCw);
  m_phoneButton->setChecked (m_showPhone);
  m_digiButton->setChecked (m_showDigi);
  updateFilterButtons ();

  auto filter_changed = [this] {
    m_showCw = m_cwButton->isChecked ();
    m_showPhone = m_phoneButton->isChecked ();
    m_showDigi = m_digiButton->isChecked ();
    updateFilterButtons ();
    applyFilters ();
    Q_EMIT filtersChanged ();
  };
  connect (m_cwButton, &QPushButton::toggled, this, filter_changed);
  connect (m_phoneButton, &QPushButton::toggled, this, filter_changed);
  connect (m_digiButton, &QPushButton::toggled, this, filter_changed);

  auto * filter_row = new QHBoxLayout;
  filter_row->addWidget (new QLabel {tr ("Show"), this});
  filter_row->addWidget (m_cwButton);
  filter_row->addWidget (m_phoneButton);
  filter_row->addWidget (m_digiButton);
  filter_row->addStretch (1);

  m_table = new QTableWidget {0, 5, this};
  m_table->setHorizontalHeaderLabels ({
      tr ("Time"),
      tr ("Frequency"),
      tr ("Callsign"),
      tr ("Comment"),
      tr ("Spotter"),
    });
  m_table->setSelectionBehavior (QAbstractItemView::SelectRows);
  m_table->setSelectionMode (QAbstractItemView::SingleSelection);
  m_table->setEditTriggers (QAbstractItemView::NoEditTriggers);
  m_table->verticalHeader ()->setVisible (false);
  m_table->horizontalHeader ()->setStretchLastSection (true);
  m_table->setAlternatingRowColors (true);
  connect (m_table, &QTableWidget::cellClicked, this, [this] (int row, int) {
      auto * item = m_table->item (row, 1);
      if (!item)
        {
          return;
        }
      bool ok = false;
      double const khz = item->data (Qt::UserRole).toDouble (&ok);
      if (ok && khz > 0.0)
        {
          Q_EMIT spotActivated (khz);
        }
    });

  auto * hint = new QLabel {tr ("Click a spot to tune the radio to that frequency."), this};
  hint->setWordWrap (true);

  auto * layout = new QVBoxLayout {this};
  layout->addLayout (server_row);
  layout->addWidget (m_endpointLabel);
  layout->addLayout (filter_row);
  layout->addWidget (m_statusLabel);
  layout->addWidget (m_table, 1);
  layout->addWidget (hint);

  m_network = new QNetworkAccessManager {this};
  m_spotNetwork = new QNetworkAccessManager {this};
  m_socket = new QTcpSocket {this};
  connect (m_socket, &QTcpSocket::readyRead, this, &DxClusterWindow::handleTelnetData);
  connect (m_socket, &QTcpSocket::connected, this, [this] {
      Server const server = currentServer ();
      setStatus (tr ("Connected to %1 port %2. Waiting for the login prompt.")
                 .arg (server.host)
                 .arg (server.port));
    });
  connect (m_socket, &QAbstractSocket::errorOccurred, this, [this] (QAbstractSocket::SocketError) {
      if (!m_running || currentServer ().kind != ServerKind::Telnet)
        {
          return;
        }
      Server const server = currentServer ();
      setStatus (tr ("Could not read spots from %1 port %2: %3")
                 .arg (server.host)
                 .arg (server.port)
                 .arg (m_socket->errorString ()));
      if (m_spotPending)
        {
          finishSpotSend (false, tr ("The spot was not sent to %1: %2")
                          .arg (server.name, m_socket->errorString ()));
        }
    });
  connect (m_socket, &QTcpSocket::disconnected, this, [this] {
      m_telnetLoggedIn = false;
      if (m_spotPending && currentServer ().kind == ServerKind::Telnet)
        {
          finishSpotSend (false, tr ("%1 %2 is not connected. The spot was not sent.")
                          .arg (currentServer ().name, currentServer ().host));
        }
    });
  m_timer = new QTimer {this};
  m_timer->setInterval (20000);
  m_spotTimer = new QTimer {this};
  m_spotTimer->setSingleShot (true);
  m_spotTimer->setInterval (8000);
  connect (m_spotTimer, &QTimer::timeout, this, [this] {
      if (!m_spotPending)
        {
          return;
        }
      finishSpotSend (false, tr ("The cluster did not confirm the spot. The spot was not sent."));
    });
  connect (m_timer, &QTimer::timeout, this, [this] {
      // Telnet clusters keep sending spots. DX Summit is polled.
      if (currentServer ().kind == ServerKind::Summit)
        {
          refresh ();
        }
    });
  connect (m_serverCombo, QOverload<int>::of (&QComboBox::currentIndexChanged), this, [this] (int) {
      Server const server = currentServer ();
      m_endpointLabel->setText (tr ("Host %1, port %2").arg (server.host).arg (server.port));
      Q_EMIT serverChanged (server.host);
      if (m_running)
        {
          m_summitReady = false;
          m_spots.clear ();
          applyFilters ();
          refresh ();
        }
    });

  Server const server = currentServer ();
  m_endpointLabel->setText (tr ("Host %1, port %2").arg (server.host).arg (server.port));
  setStatus (tr ("DX Cluster is off."));
}

void DxClusterWindow::setServerHost (QString const& host)
{
  int const index = m_serverCombo->findData (host);
  if (index >= 0)
    {
      m_serverCombo->setCurrentIndex (index);
    }
}

QString DxClusterWindow::serverHost () const
{
  return currentServer ().host;
}

int DxClusterWindow::serverPort () const
{
  return currentServer ().port;
}

void DxClusterWindow::setLoginCall (QString const& call)
{
  m_loginCall = call.trimmed ().toUpper ();
}

QVector<DxClusterWindow::ClusterChoice> DxClusterWindow::clusterChoices () const
{
  QVector<ClusterChoice> choices;
  for (Server const& server : m_servers)
    {
      ClusterChoice choice;
      choice.name = server.name;
      choice.host = server.host;
      choice.port = server.port;
      choices.push_back (choice);
    }
  return choices;
}

bool DxClusterWindow::clusterConnected (QString const& host) const
{
  if (!m_running || host.isEmpty () || currentServer ().host != host)
    {
      return false;
    }
  if (currentServer ().kind == ServerKind::Summit)
    {
      return m_summitReady;
    }
  return m_socket
      && m_socket->state () == QAbstractSocket::ConnectedState
      && m_telnetLoggedIn;
}

QString DxClusterWindow::spotFrequencyText () const
{
  return QString::number (m_spotFrequencyKhz, 'f', 1);
}

QString DxClusterWindow::spotComment () const
{
  if (!m_spotComment.trimmed ().isEmpty ())
    {
      return m_spotComment.trimmed ();
    }
  QString comment = m_spotMode.trimmed ();
  if (!m_spotBand.trimmed ().isEmpty ())
    {
      if (!comment.isEmpty ())
        {
          comment += QLatin1Char (' ');
        }
      comment += m_spotBand.trimmed ();
    }
  return comment;
}

void DxClusterWindow::finishSpotSend (bool sent, QString const& detail)
{
  if (!m_spotPending)
    {
      return;
    }
  m_spotPending = false;
  if (m_spotTimer)
    {
      m_spotTimer->stop ();
    }
  if (m_spotReply)
    {
      m_spotReply->abort ();
      m_spotReply = nullptr;
    }
  Q_EMIT spotSendFinished (sent, detail);
}

void DxClusterWindow::sendSpot (QString const& host, QString const& dxCall, double frequency_khz,
                                QString const& mode, QString const& band, QString const& comment)
{
  if (m_spotPending)
    {
      Q_EMIT spotSendFinished (false, tr ("A spot is already being sent. The new spot was not sent."));
      return;
    }

  m_spotHost = host;
  m_spotDxCall = dxCall.trimmed ().toUpper ();
  m_spotFrequencyKhz = frequency_khz;
  m_spotMode = mode.trimmed ();
  m_spotBand = band.trimmed ();
  m_spotComment = comment.trimmed ();

  if (!m_running)
    {
      Q_EMIT spotSendFinished (false, tr ("DX Cluster is off. The spot was not sent."));
      return;
    }
  if (m_loginCall.isEmpty ())
    {
      Q_EMIT spotSendFinished (false, tr ("Set the station callsign before sending a spot. The spot was not sent."));
      return;
    }
  if (m_spotDxCall.isEmpty () || !(m_spotFrequencyKhz > 0.0))
    {
      Q_EMIT spotSendFinished (false, tr ("The spot needs a callsign and a frequency. The spot was not sent."));
      return;
    }
  if (!clusterConnected (host))
    {
      QString name = host;
      for (Server const& server : m_servers)
        {
          if (server.host == host)
            {
              name = server.name;
              break;
            }
        }
      Q_EMIT spotSendFinished (false, tr ("%1 %2 is not connected. The spot was not sent.").arg (name, host));
      return;
    }

  m_spotPending = true;
  if (currentServer ().kind == ServerKind::Summit)
    {
      sendSummitSpot ();
      return;
    }

  QString const command = QStringLiteral ("DX %1 %2 %3\r\n")
      .arg (spotFrequencyText (), m_spotDxCall, spotComment ());
  m_socket->write (command.toLatin1 ());
  m_spotTimer->start ();
}

void DxClusterWindow::sendSummitSpot ()
{
  Server const server = currentServer ();
  QUrl url;
  url.setScheme (QStringLiteral ("https"));
  url.setHost (server.host);
  url.setPort (server.port);
  url.setPath (QStringLiteral ("/api/v1/spots"));

  QJsonObject body;
  body.insert (QStringLiteral ("de_call"), m_loginCall);
  body.insert (QStringLiteral ("dx_call"), m_spotDxCall);
  body.insert (QStringLiteral ("frequency"), spotFrequencyText ());
  body.insert (QStringLiteral ("info"), spotComment ());

  QNetworkRequest request {url};
  request.setHeader (QNetworkRequest::UserAgentHeader, QStringLiteral ("WSJT-Z DX Cluster"));
  request.setHeader (QNetworkRequest::ContentTypeHeader, QStringLiteral ("application/json"));
  request.setRawHeader ("Accept", "application/json");
  m_spotReply = m_spotNetwork->post (request, QJsonDocument {body}.toJson (QJsonDocument::Compact));
  connect (m_spotReply, &QNetworkReply::finished, this, [this] {
      auto * reply = m_spotReply;
      m_spotReply = nullptr;
      if (!reply)
        {
          return;
        }
      reply->deleteLater ();
      if (!m_spotPending)
        {
          return;
        }
      Server const server = currentServer ();
      if (reply->error () != QNetworkReply::NoError)
        {
          finishSpotSend (false, tr ("The spot was not sent to %1: %2")
                          .arg (server.name, reply->errorString ()));
          return;
        }
      QJsonParseError parse_error;
      QJsonDocument const document = QJsonDocument::fromJson (reply->readAll (), &parse_error);
      QString const status = document.object ().value (QStringLiteral ("status")).toString ();
      if (parse_error.error != QJsonParseError::NoError || status != QLatin1String ("ok"))
        {
          QString const detail = status.isEmpty () ? reply->errorString () : status;
          finishSpotSend (false, tr ("The spot was not sent to %1: %2").arg (server.name, detail));
          return;
        }
      // DX Summit answers {"status":"ok"} even when it drops an incomplete spot.
      // The new spot can take a moment to appear in the public list.
      m_spotConfirmTries = 0;
      confirmSummitSpot ();
    });
}

void DxClusterWindow::confirmSummitSpot ()
{
  Server const server = currentServer ();
  QUrl url;
  url.setScheme (QStringLiteral ("https"));
  url.setHost (server.host);
  url.setPort (server.port);
  url.setPath (QStringLiteral ("/api/v1/spots"));
  QUrlQuery query;
  // This endpoint ignores dx_call and returns the newest spots.
  query.addQueryItem (QStringLiteral ("limit"), QStringLiteral ("120"));
  url.setQuery (query);

  QNetworkRequest request {url};
  request.setHeader (QNetworkRequest::UserAgentHeader, QStringLiteral ("WSJT-Z DX Cluster"));
  request.setRawHeader ("Accept", "application/json");
  m_spotReply = m_spotNetwork->get (request);
  connect (m_spotReply, &QNetworkReply::finished, this, [this] {
      auto * reply = m_spotReply;
      m_spotReply = nullptr;
      if (!reply)
        {
          return;
        }
      reply->deleteLater ();
      if (!m_spotPending)
        {
          return;
        }
      Server const server = currentServer ();
      auto retry_or_fail = [this] (QString const& detail) {
          ++m_spotConfirmTries;
          if (m_spotConfirmTries < 6)
            {
              QTimer::singleShot (700, this, [this] {
                  if (m_spotPending)
                    {
                      confirmSummitSpot ();
                    }
                });
              return;
            }
          finishSpotSend (false, detail);
        };
      if (reply->error () != QNetworkReply::NoError)
        {
          retry_or_fail (tr ("DX Summit answered, but the spot could not be checked: %1")
                         .arg (reply->errorString ()));
          return;
        }
      QJsonParseError parse_error;
      QJsonDocument const document = QJsonDocument::fromJson (reply->readAll (), &parse_error);
      if (parse_error.error != QJsonParseError::NoError || !document.isArray ())
        {
          retry_or_fail (tr ("DX Summit answered, but the spot list could not be read."));
          return;
        }
      bool found = false;
      for (QJsonValue const& value : document.array ())
        {
          QJsonObject const spot = value.toObject ();
          if (spot.value (QStringLiteral ("dx_call")).toString ().compare (m_spotDxCall, Qt::CaseInsensitive) != 0)
            {
              continue;
            }
          double const frequency = spot.value (QStringLiteral ("frequency")).toDouble ();
          if (qAbs (frequency - m_spotFrequencyKhz) > 0.15)
            {
              continue;
            }
          QString spotter = spot.value (QStringLiteral ("de_call")).toString ().toUpper ();
          int const suffix = spotter.indexOf (QLatin1Char ('-'));
          if (suffix > 0)
            {
              spotter = spotter.left (suffix);
            }
          if (spotter != m_loginCall)
            {
              continue;
            }
          found = true;
          break;
        }
      if (!found)
        {
          retry_or_fail (tr ("DX Summit did not list the spot. The spot was not sent."));
          return;
        }
      finishSpotSend (true, tr ("Spot sent to %1: %2 %3 kHz %4 %5. Comment: %6")
                      .arg (server.name, m_spotDxCall, spotFrequencyText (), m_spotMode, m_spotBand,
                            spotComment ()));
    });
}

void DxClusterWindow::noteTelnetSpotReply (QString const& line)
{
  if (!m_spotPending)
    {
      return;
    }
  QString const upper = line.toUpper ();
  if (upper.contains (QLatin1String ("DUPLICATE"))
      || upper.contains (QLatin1String ("INVALID"))
      || upper.contains (QLatin1String ("SORRY"))
      || upper.contains (QLatin1String ("NOT ALLOWED"))
      || upper.contains (QLatin1String ("PERMISSION"))
      || upper.contains (QLatin1String ("UNKNOWN COMMAND"))
      || upper.contains (QLatin1String ("NEED A FREQUENCY")))
    {
      finishSpotSend (false, tr ("The spot was not sent to %1: %2")
                      .arg (currentServer ().name, line));
      return;
    }
  if (!upper.contains (m_spotDxCall))
    {
      return;
    }
  bool const frequency_seen = line.contains (spotFrequencyText ())
      || line.contains (QString::number (m_spotFrequencyKhz, 'f', 0));
  if (!frequency_seen)
    {
      return;
    }
  finishSpotSend (true, tr ("Spot sent to %1: %2 %3 kHz %4 %5. Comment: %6")
                  .arg (currentServer ().name, m_spotDxCall, spotFrequencyText (), m_spotMode, m_spotBand,
                        spotComment ()));
}

void DxClusterWindow::setModeFilters (bool cw, bool phone, bool digi)
{
  m_showCw = cw;
  m_showPhone = phone;
  m_showDigi = digi;
  bool const cw_blocked = m_cwButton->blockSignals (true);
  bool const phone_blocked = m_phoneButton->blockSignals (true);
  bool const digi_blocked = m_digiButton->blockSignals (true);
  m_cwButton->setChecked (cw);
  m_phoneButton->setChecked (phone);
  m_digiButton->setChecked (digi);
  m_cwButton->blockSignals (cw_blocked);
  m_phoneButton->blockSignals (phone_blocked);
  m_digiButton->blockSignals (digi_blocked);
  updateFilterButtons ();
  applyFilters ();
}

bool DxClusterWindow::cwFilter () const { return m_showCw; }
bool DxClusterWindow::phoneFilter () const { return m_showPhone; }
bool DxClusterWindow::digiFilter () const { return m_showDigi; }

void DxClusterWindow::start ()
{
  m_running = true;
  show ();
  raise ();
  activateWindow ();
  refresh ();
  m_timer->start ();
}

void DxClusterWindow::closeConnections ()
{
  m_timer->stop ();
  m_summitReady = false;
  if (m_spotPending)
    {
      finishSpotSend (false, tr ("DX Cluster is off. The spot was not sent."));
    }
  if (m_reply)
    {
      m_reply->abort ();
      m_reply = nullptr;
    }
  if (m_spotReply)
    {
      m_spotReply->abort ();
      m_spotReply = nullptr;
    }
  if (m_socket)
    {
      m_socket->abort ();
    }
  m_telnetBuffer.clear ();
  m_telnetLoggedIn = false;
  m_telnetLoginSent = false;
}

void DxClusterWindow::stop ()
{
  m_running = false;
  closeConnections ();
  hide ();
  setStatus (tr ("DX Cluster is off."));
}

void DxClusterWindow::closeEvent (QCloseEvent * event)
{
  stop ();
  Q_EMIT closedByUser ();
  event->accept ();
}

DxClusterWindow::Server DxClusterWindow::currentServer () const
{
  int const index = m_serverCombo ? m_serverCombo->currentIndex () : 0;
  if (index >= 0 && index < m_servers.size ())
    {
      return m_servers.at (index);
    }
  return m_servers.front ();
}

void DxClusterWindow::setStatus (QString const& text)
{
  m_statusLabel->setText (text);
}

void DxClusterWindow::updateFilterButtons ()
{
  m_cwButton->setStyleSheet (filterStyle (m_cwButton->isChecked ()));
  m_phoneButton->setStyleSheet (filterStyle (m_phoneButton->isChecked ()));
  m_digiButton->setStyleSheet (filterStyle (m_digiButton->isChecked ()));
}

DxClusterWindow::SpotMode DxClusterWindow::classifySpot (double frequency_khz, QString const& comment)
{
  QString text = comment.toUpper ();
  text.replace (QLatin1Char ('-'), QLatin1Char (' '));
  QString const compact = QString {text}.remove (QLatin1Char (' '));

  bool const digi_comment =
      compact.contains (QLatin1String ("FT8"))
      || compact.contains (QLatin1String ("FT4"))
      || compact.contains (QLatin1String ("FT2"))
      || compact.contains (QLatin1String ("JT65"))
      || compact.contains (QLatin1String ("JT9"))
      || compact.contains (QLatin1String ("JT4"))
      || compact.contains (QLatin1String ("Q65"))
      || compact.contains (QLatin1String ("MSK144"))
      || compact.contains (QLatin1String ("FST4"))
      || compact.contains (QLatin1String ("RTTY"))
      || compact.contains (QLatin1String ("PSK"))
      || compact.contains (QLatin1String ("JS8"))
      || compact.contains (QLatin1String ("WSPR"))
      || compact.contains (QLatin1String ("OLIVIA"))
      || compact.contains (QLatin1String ("MFSK"))
      || hasToken (text, QStringLiteral ("DIGI"))
      || hasToken (text, QStringLiteral ("DATA"))
      || hasToken (text, QStringLiteral ("JT"));
  if (digi_comment)
    {
      return SpotMode::Digi;
    }
  if (hasToken (text, QStringLiteral ("CW")))
    {
      return SpotMode::Cw;
    }
  if (hasToken (text, QStringLiteral ("SSB"))
      || hasToken (text, QStringLiteral ("USB"))
      || hasToken (text, QStringLiteral ("LSB"))
      || hasToken (text, QStringLiteral ("PHONE"))
      || hasToken (text, QStringLiteral ("FONIA"))
      || hasToken (text, QStringLiteral ("AM"))
      || hasToken (text, QStringLiteral ("FM")))
    {
      return SpotMode::Phone;
    }

  double const digi_centers[] = {
      1840.0, 3573.0, 5357.0, 7074.0, 10136.0, 14074.0, 18100.0, 21074.0, 24915.0, 28074.0,
      3575.0, 7047.5, 14080.0, 18104.0, 21140.0, 28180.0,
      1838.0, 3570.0, 7076.0, 14076.0, 21076.0,
      3590.0, 14090.0, 21090.0
    };
  for (double center : digi_centers)
    {
      if (nearFrequency (frequency_khz, center, 3.0))
        {
          return SpotMode::Digi;
        }
    }

  struct Segment { double low; double cw_end; double high; };
  Segment const bands[] = {
      {1800.0, 1838.0, 2000.0},
      {3500.0, 3560.0, 3800.0},
      {5351.5, 5354.0, 5366.5},
      {7000.0, 7040.0, 7200.0},
      {10100.0, 10130.0, 10150.0},
      {14000.0, 14070.0, 14350.0},
      {18068.0, 18095.0, 18168.0},
      {21000.0, 21070.0, 21450.0},
      {24890.0, 24910.0, 24990.0},
      {28000.0, 28070.0, 29700.0},
    };
  for (Segment const& band : bands)
    {
      if (frequency_khz >= band.low && frequency_khz <= band.high)
        {
          return frequency_khz < band.cw_end ? SpotMode::Cw : SpotMode::Phone;
        }
    }
  return SpotMode::Unknown;
}

bool DxClusterWindow::spotVisible (Spot const& spot) const
{
  switch (spot.mode)
    {
    case SpotMode::Cw: return m_showCw;
    case SpotMode::Phone: return m_showPhone;
    case SpotMode::Digi: return m_showDigi;
    case SpotMode::Unknown:
      // Keep unclassified spots out of the default digital view.
      return m_showCw && m_showPhone && m_showDigi;
    }
  return false;
}

void DxClusterWindow::applyFilters ()
{
  m_table->setRowCount (0);
  int shown = 0;
  for (Spot const& spot : m_spots)
    {
      if (!spotVisible (spot))
        {
          continue;
        }
      int const row = m_table->rowCount ();
      m_table->insertRow (row);
      m_table->setItem (row, 0, new QTableWidgetItem {spot.time});
      auto * frequency_item = new QTableWidgetItem {QString::number (spot.frequency_khz, 'f', 1)};
      frequency_item->setData (Qt::UserRole, spot.frequency_khz);
      frequency_item->setTextAlignment (Qt::AlignRight | Qt::AlignVCenter);
      m_table->setItem (row, 1, frequency_item);
      m_table->setItem (row, 2, new QTableWidgetItem {spot.call});
      m_table->setItem (row, 3, new QTableWidgetItem {spot.comment});
      m_table->setItem (row, 4, new QTableWidgetItem {spot.spotter});
      ++shown;
    }
  m_table->resizeColumnsToContents ();

  if (!m_running)
    {
      return;
    }
  Server const server = currentServer ();
  if (m_spots.isEmpty ())
    {
      return;
    }
  setStatus (tr ("Connected to %1 port %2. Showing %3 of %4 spots.")
             .arg (server.host)
             .arg (server.port)
             .arg (shown)
             .arg (m_spots.size ()));
}

void DxClusterWindow::refresh ()
{
  if (!m_running)
    {
      return;
    }

  Server const server = currentServer ();
  if (server.kind == ServerKind::Telnet)
    {
      connectTelnet ();
      return;
    }

  if (m_socket)
    {
      m_socket->abort ();
    }
  if (m_reply)
    {
      m_reply->abort ();
      m_reply = nullptr;
    }

  m_endpointLabel->setText (tr ("Host %1, port %2").arg (server.host).arg (server.port));
  setStatus (tr ("Connecting to %1 port %2...").arg (server.host).arg (server.port));

  QUrl url;
  url.setScheme (QStringLiteral ("https"));
  url.setHost (server.host);
  url.setPort (server.port);
  url.setPath (QStringLiteral ("/api/v1/spots"));
  QUrlQuery query;
  query.addQueryItem (QStringLiteral ("limit"), QStringLiteral ("120"));
  url.setQuery (query);

  QNetworkRequest request {url};
  request.setHeader (QNetworkRequest::UserAgentHeader, QStringLiteral ("WSJT-Z DX Cluster"));
  request.setRawHeader ("Accept", "application/json");
  m_reply = m_network->get (request);
  connect (m_reply, &QNetworkReply::finished, this, [this] {
      auto * reply = m_reply;
      m_reply = nullptr;
      if (reply)
        {
          handleReply (reply);
          reply->deleteLater ();
        }
    });
}

void DxClusterWindow::handleReply (QNetworkReply * reply)
{
  if (!m_running)
    {
      return;
    }
  Server const server = currentServer ();
  if (reply->error () != QNetworkReply::NoError)
    {
      m_summitReady = false;
      setStatus (tr ("Could not read spots from %1 port %2: %3")
                 .arg (server.host)
                 .arg (server.port)
                 .arg (reply->errorString ()));
      return;
    }

  QJsonParseError parse_error;
  QJsonDocument const document = QJsonDocument::fromJson (reply->readAll (), &parse_error);
  if (parse_error.error != QJsonParseError::NoError || !document.isArray ())
    {
      m_summitReady = false;
      setStatus (tr ("DX Summit returned spots that could not be read."));
      return;
    }
  m_summitReady = true;

  m_spots.clear ();
  QJsonArray const spots = document.array ();
  for (QJsonValue const& value : spots)
    {
      if (!value.isObject ())
        {
          continue;
        }
      QJsonObject const spot = value.toObject ();
      Spot row;
      row.frequency_khz = spot.value (QStringLiteral ("frequency")).toDouble ();
      row.time = spot.value (QStringLiteral ("time")).toString ();
      int const t = row.time.indexOf (QLatin1Char ('T'));
      if (t >= 0)
        {
          row.time = row.time.mid (t + 1);
        }
      row.call = spot.value (QStringLiteral ("dx_call")).toString ();
      row.comment = spot.value (QStringLiteral ("info")).toString ();
      row.spotter = spot.value (QStringLiteral ("de_call")).toString ();
      row.mode = classifySpot (row.frequency_khz, row.comment);
      m_spots.push_back (row);
    }

  applyFilters ();
}

void DxClusterWindow::connectTelnet ()
{
  Server const server = currentServer ();
  m_endpointLabel->setText (tr ("Host %1, port %2").arg (server.host).arg (server.port));
  if (m_reply)
    {
      m_reply->abort ();
      m_reply = nullptr;
    }
  m_spots.clear ();
  applyFilters ();
  m_telnetBuffer.clear ();
  m_telnetLoggedIn = false;
  m_telnetLoginSent = false;

  if (m_loginCall.isEmpty ())
    {
      setStatus (tr ("Set the station callsign before connecting to %1 port %2.")
                 .arg (server.host)
                 .arg (server.port));
      return;
    }

  setStatus (tr ("Connecting to %1 port %2...").arg (server.host).arg (server.port));
  m_socket->abort ();
  m_socket->connectToHost (server.host, static_cast<quint16> (server.port));
}

void DxClusterWindow::handleTelnetData ()
{
  if (!m_running || currentServer ().kind != ServerKind::Telnet)
    {
      return;
    }

  QByteArray const incoming = m_socket->readAll ();
  QByteArray cleaned;
  cleaned.reserve (incoming.size ());
  for (int i = 0; i < incoming.size (); ++i)
    {
      unsigned char const byte = static_cast<unsigned char> (incoming.at (i));
      if (byte == 255 && i + 1 < incoming.size ())
        {
          unsigned char const command = static_cast<unsigned char> (incoming.at (i + 1));
          if ((command == 251 || command == 252 || command == 253 || command == 254) && i + 2 < incoming.size ())
            {
              unsigned char const option = static_cast<unsigned char> (incoming.at (i + 2));
              QByteArray reply;
              reply.append (char (255));
              reply.append (static_cast<char> (command == 251 || command == 252 ? 254 : 252));
              reply.append (static_cast<char> (option));
              m_socket->write (reply);
              i += 2;
              continue;
            }
          i += 1;
          continue;
        }
      if (byte == '\r' || (byte < 32 && byte != '\n' && byte != '\t'))
        {
          continue;
        }
      cleaned.append (static_cast<char> (byte));
    }
  m_telnetBuffer.append (cleaned);

  QString const pending = QString::fromLatin1 (m_telnetBuffer);
  if (!m_telnetLoginSent
      && (pending.contains (QLatin1String ("login:"), Qt::CaseInsensitive)
          || pending.contains (QLatin1String ("please enter your call"), Qt::CaseInsensitive)))
    {
      m_socket->write ((m_loginCall + QStringLiteral ("\r\n")).toLatin1 ());
      m_telnetLoginSent = true;
    }

  while (true)
    {
      int const newline = m_telnetBuffer.indexOf ('\n');
      if (newline < 0)
        {
          break;
        }
      QByteArray const raw_line = m_telnetBuffer.left (newline);
      m_telnetBuffer.remove (0, newline + 1);
      handleTelnetLine (QString::fromLatin1 (raw_line).trimmed ());
    }
}

void DxClusterWindow::handleTelnetLine (QString const& line)
{
  if (line.isEmpty ())
    {
      return;
    }
  noteTelnetSpotReply (line);

  if (line.contains (QLatin1String ("invalid call"), Qt::CaseInsensitive))
    {
      setStatus (tr ("Could not read spots from %1 port %2: %3")
                 .arg (currentServer ().host)
                 .arg (currentServer ().port)
                 .arg (line));
      return;
    }

  static QRegularExpression const live_spot {
      QStringLiteral (R"(^DX de\s+(\S+):\s*([0-9]+(?:\.[0-9]+)?)\s+(\S+)\s+(.*?)\s+(\d{4}Z)\s*$)")
    };
  static QRegularExpression const old_spot {
      QStringLiteral (R"(^\s*([0-9]+(?:\.[0-9]+)?)\s+(\S+)\s+\S+\s+(\d{4}Z)\s+(.*?)\s*<([^>]+)>\s*$)")
    };

  QRegularExpressionMatch match = live_spot.match (line);
  if (match.hasMatch ())
    {
      Spot spot;
      spot.spotter = match.captured (1);
      spot.frequency_khz = match.captured (2).toDouble ();
      spot.call = match.captured (3);
      spot.comment = match.captured (4).trimmed ();
      spot.time = match.captured (5);
      addSpot (spot);
      return;
    }

  match = old_spot.match (line);
  if (match.hasMatch ())
    {
      Spot spot;
      spot.frequency_khz = match.captured (1).toDouble ();
      spot.call = match.captured (2);
      spot.time = match.captured (3);
      spot.comment = match.captured (4).trimmed ();
      spot.spotter = match.captured (5);
      addSpot (spot);
      return;
    }

  if (!m_telnetLoggedIn
      && (line.contains (QLatin1Char ('>'))
          || line.startsWith (QLatin1String ("Hello "), Qt::CaseInsensitive)))
    {
      m_telnetLoggedIn = true;
      m_socket->write ("sh/dx 40\r\n");
    }
}

void DxClusterWindow::addSpot (Spot spot)
{
  if (!(spot.frequency_khz > 0.0) || spot.call.isEmpty ())
    {
      return;
    }
  spot.mode = classifySpot (spot.frequency_khz, spot.comment);
  m_spots.prepend (spot);
  while (m_spots.size () > 200)
    {
      m_spots.removeLast ();
    }
  applyFilters ();
}
