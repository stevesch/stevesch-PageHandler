#include <ArduinoJson.h>
#include <limits>
#include <vector>

#include "./webSocketHandler.h"

// #include <ArduinoJson.h>

WebSocketHandler::WebSocketHandler() : mWebSocket(0)
{
}

WebSocketHandler::~WebSocketHandler()
{
  if (mWebSocket) {
    mWebSocket->closeAll();
    delete mWebSocket;
    mWebSocket = 0;
  }
}

// Allocate the WebSocket and attach the event handler
void WebSocketHandler::allocateWebSocket(AsyncWebServer *server)
{
  if (mWebSocket)
  {
    // Already allocated & added once; keep stable lifetime
    return;
  }
  mWebSocket = new AsyncWebSocket("/ws");
  mWebSocket->onEvent([this](AsyncWebSocket *server, AsyncWebSocketClient *client, AwsEventType type, void *arg, uint8_t *data, size_t len)
              { this->onEvent(server, client, type, arg, data, len); });
  server->addHandler(mWebSocket);
}

// Send sensor updates to clients based on their subscriptions
// void WebSocketHandler::sendSensorUpdates()
// {
//   StaticJsonDocument<200> jsonDoc;

//   for (auto &clientEntry : clients)
//   {
//     uint32_t clientID = clientEntry.first;
//     const std::set<String> &subscriptions = clientEntry.second.subscribedVariables;

//     jsonDoc.clear();

//     if (subscriptions.find("sensor1") != subscriptions.end())
//     {
//       jsonDoc["sensor1"] = sensorValue1;
//     }
//     if (subscriptions.find("sensor2") != subscriptions.end())
//     {
//       jsonDoc["sensor2"] = sensorValue2;
//     }
//     if (subscriptions.find("param1") != subscriptions.end())
//     {
//       jsonDoc["param1"] = param1;
//     }
//     if (subscriptions.find("param2") != subscriptions.end())
//     {
//       jsonDoc["param2"] = param2;
//     }

//     if (!jsonDoc.isNull())
//     {
//       String message;
//       serializeJson(jsonDoc, message);
//       mWebSocket->text(clientID, message);
//     }
//   }
// }

void WebSocketHandler::queueBroadcast(const String& payload)
{
  queueBroadcast(String(payload));
}

void WebSocketHandler::queueBroadcast(String&& payload)
{
  if (!payload.length()) {
    return;
  }

  QueuedMessage message;
  message.id = mNextMessageId++;
  message.payload = std::move(payload);
  mBroadcastQueue.push_back(std::move(message));
  trimQueueToLimit();
}

bool WebSocketHandler::sendDirect(AsyncWebSocketClient *client, const String &payload)
{
  if (!client || !client->canSend()) {
    return false;
  }
  client->text(payload);
  return true;
}

bool WebSocketHandler::hasSubscribers(const String& name) const
{
  if (clients.empty()) {
    return false;
  }

  const String wildcard("*");
  for (const auto &entry : clients) {
    const auto &subs = entry.second.subscribedVariables;
    if (subs.empty()) {
      continue;
    }
    if (subs.find(wildcard) != subs.end()) {
      return true;
    }
    if (subs.find(name) != subs.end()) {
      return true;
    }
  }

  return false;
}

void WebSocketHandler::trimQueueToLimit()
{
  if (mBroadcastQueue.size() <= kMaxQueuedMessages) {
    return;
  }

  while (mBroadcastQueue.size() > kMaxQueuedMessages) {
    const auto droppedId = mBroadcastQueue.front().id;
    mBroadcastQueue.pop_front();
    Serial.printf("### Dropping broadcast message %u due to queue overflow\n", droppedId);
    for (auto &entry : clients) {
      if (entry.second.lastSentId < droppedId) {
        entry.second.lastSentId = droppedId;
      }
    }
  }
}

uint32_t WebSocketHandler::newestMessageId() const
{
  if (mBroadcastQueue.empty()) {
    return mNextMessageId ? (mNextMessageId - 1) : 0;
  }
  return mBroadcastQueue.back().id;
}

void WebSocketHandler::purgeAcknowledged()
{
  if (mBroadcastQueue.empty()) {
    return;
  }

  if (clients.empty()) {
    mBroadcastQueue.clear();
    return;
  }

  uint32_t minAck = std::numeric_limits<uint32_t>::max();
  bool haveAck = false;
  for (const auto &entry : clients) {
    minAck = std::min(minAck, entry.second.lastSentId);
    haveAck = true;
  }

  if (!haveAck) {
    return;
  }

  while (!mBroadcastQueue.empty() && mBroadcastQueue.front().id <= minAck) {
    mBroadcastQueue.pop_front();
  }
}

void WebSocketHandler::flush()
{
  if (!mWebSocket || mBroadcastQueue.empty()) {
    purgeAcknowledged();
    return;
  }

  std::vector<uint32_t> staleClients;

  for (auto &entry : clients) {
    const uint32_t id = entry.first;
    auto &clientData = entry.second;
    AsyncWebSocketClient *client = mWebSocket->client(id);
    if (!client) {
      staleClients.push_back(id);
      continue;
    }

    bool sentAny = false;
    for (const auto &message : mBroadcastQueue) {
      if (message.id <= clientData.lastSentId) {
        continue;
      }
      if (!client->canSend()) {
        break;
      }

      client->text(message.payload);
      clientData.lastSentId = message.id;
      clientData.stalledFlushes = 0;
      sentAny = true;
    }

    if (!sentAny) {
      if (!client->canSend()) {
        if (clientData.stalledFlushes < kMaxStalledFlushes) {
          ++clientData.stalledFlushes;
        }
        if (clientData.stalledFlushes >= kMaxStalledFlushes) {
          Serial.printf("### Closing stalled websocket client %u\n", id);
          client->close();
          staleClients.push_back(id);
          continue;
        }
      } else {
        clientData.stalledFlushes = 0;
      }
    }
  }

  if (!staleClients.empty()) {
    for (uint32_t id : staleClients) {
      clients.erase(id);
    }
  }

  purgeAcknowledged();
}

// Handle resetting the WebSocket and clearing client data after Wi-Fi reconnects
void WebSocketHandler::clearWebSocket()
{
  // delete mWebSocket;
  // mWebSocket = 0;
  // clients.clear();
  closeAll();
}

void WebSocketHandler::closeAll()
{
  if (mWebSocket) {
    mWebSocket->closeAll();     // drops all clients, server keeps handler
  }
  clients.clear();
  mBroadcastQueue.clear();
}

// Handle WebSocket messages from clients (subscriptions and parameter changes)
void WebSocketHandler::handleWebSocketMessage(AsyncWebSocketClient *client, uint8_t *data, size_t len)
{
  StaticJsonDocument<200> jsonDoc;
  DeserializationError error = deserializeJson(jsonDoc, data, len);

  if (error)
  {
    Serial.println("Failed to parse WebSocket message");
    return;
  }

  uint32_t clientID = client->id();

  if (jsonDoc.containsKey("subscribe"))
  {
    JsonArray subscribeArray = jsonDoc["subscribe"].as<JsonArray>();
    clients[clientID].subscribedVariables.clear();

    for (JsonVariant value : subscribeArray)
    {
      clients[clientID].subscribedVariables.insert(value.as<String>());
    }

    Serial.printf("Client %u subscribed to: ", clientID);
    for (const auto &var : clients[clientID].subscribedVariables)
    {
      Serial.print(var + " ");
    }
    Serial.println();
  }

  if (jsonDoc.containsKey("set"))
  {
    JsonObject kvObject = jsonDoc["set"].as<JsonObject>();
    for (auto iter=kvObject.begin(); iter != kvObject.end(); ++iter)
    {
      const auto keyRef = iter->key();
      const auto valueRef = iter->value().as<const char*>();
      String keyStr(keyRef.c_str());
      String valueStr = valueRef ? valueRef : "";
      Serial.printf("Updating %s: %s\n", keyStr.c_str(), valueStr.c_str());
      this->handleIncomingValue(keyStr, valueStr);
    }
  }
}

// WebSocket event handler function
void WebSocketHandler::onEvent(AsyncWebSocket *server, AsyncWebSocketClient *client, AwsEventType type,
                               void *arg, uint8_t *data, size_t len)
{
  if (type == WS_EVT_CONNECT)
  {
    Serial.printf("Client %u connected\n", client->id());
    auto &clientData = clients[client->id()];
    clientData.subscribedVariables.clear();
    clientData.lastSentId = newestMessageId();
    clientData.stalledFlushes = 0;
    handleWebSocketConnect(client);
  }
  else if (type == WS_EVT_DISCONNECT)
  {
    Serial.printf("Client %u disconnected\n", client->id());
    handleWebSocketDisconnect(client);
    clients.erase(client->id());
  }
  else if (type == WS_EVT_DATA)
  {
    handleWebSocketMessage(client, data, len);
  }
}
