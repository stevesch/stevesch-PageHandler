#include <WiFi.h>
#include <ESPAsyncWebServer.h>
#include <AsyncTCP.h>
#include <algorithm>
#include <deque>
#include <map>
#include <set>

typedef std::function<void(AsyncWebSocketClient *client)> ClientOp;
typedef std::function<void(const String &, const String &)> KeyValueOp;

class WebSocketHandler
{
public:
  WebSocketHandler();
  ~WebSocketHandler();

  bool isReady() const { return mWebSocket != nullptr; }
  bool hasClients() const { return !clients.empty(); }
  AsyncWebSocket* ws() const { return mWebSocket; }

  void allocateWebSocket(AsyncWebServer *server);
  // void sendSensorUpdates();
  void queueBroadcast(const String& payload);
  void queueBroadcast(String&& payload);
  void flush();
  void clearWebSocket();
  void closeAll(); // close all clients, keep handler instance

  size_t queuedMessages() const;
  size_t queueLimit() const;
  bool queueSaturated(size_t reserve = 0) const;

  bool sendDirect(AsyncWebSocketClient *client, const String &payload);
  bool hasSubscribers(const String& name) const;

  // connect/disconnect events
  ClientOp handleWebSocketConnect = [](AsyncWebSocketClient *) {};
  ClientOp handleWebSocketDisconnect = [](AsyncWebSocketClient *) {};

  // message event
  KeyValueOp handleIncomingValue = [](const String&, const String&) {};

private:
  struct ClientData
  {
    std::set<String> subscribedVariables;
    uint32_t lastSentId = 0;
    uint8_t stalledFlushes = 0;
  };

  std::map<uint32_t, ClientData> clients;
  AsyncWebSocket *mWebSocket;

  struct QueuedMessage
  {
    uint32_t id;
    String payload;
  };

  std::deque<QueuedMessage> mBroadcastQueue;
  uint32_t mNextMessageId = 1;

  static constexpr size_t kMaxQueuedMessages = 192;
  static constexpr uint8_t kMaxStalledFlushes = 6;

  void trimQueueToLimit();
  void purgeAcknowledged();
  uint32_t newestMessageId() const;

  void handleWebSocketMessage(AsyncWebSocketClient *client, uint8_t *data, size_t len);
  void onEvent(AsyncWebSocket *server, AsyncWebSocketClient *client, AwsEventType type,
               void *arg, uint8_t *data, size_t len);
};
