// UbiSumCOM - Puente UART <-> UDP para ESP8266
// Copyright (C) 2026 aspimaker
// www.aspimaker.es
//
// Este trabajo está licenciado bajo Creative Commons
// Reconocimiento-NoComercial-CompartirIgual 4.0 Internacional
// (CC BY-NC-SA 4.0): https://creativecommons.org/licenses/by-nc-sa/4.0/
//
// Puente UART <-> UDP para ESP8266 funcionando como punto de acceso Wi-Fi
// El PC se conecta a la red del ESP8266.
// UDP recibido  -> sale por TX del ESP8266
// Datos de RX   -> se envían por UDP (hacia el PC)

#include <Arduino.h>
#include <ESP8266WiFi.h>
#include <WiFiUdp.h>

// Para comprobar la presencia real del PC con ARP (ver bloque del LED).
#include <lwip/netif.h>
#include <lwip/etharp.h>

// ---- Configuración ----
const char *AP_SSID = "UbiSum_telemetria"; // nombre de la red Wi-Fi del ESP8266
const char *AP_PASS = "ubisum33";          // mínimo 8 caracteres (WPA2). "" = red abierta
const uint8_t AP_CHANNEL = 0;              // 0 = auto, 1..13 = canal fijo
const uint8_t AP_MAX_CONN = 2; // número máximo de clientes que pueden conectarse al AP (1..8)

// IP del ESP8266 dentro de su propia red
const IPAddress AP_IP(192, 168, 33, 1); // IP fija del ESP8266 en su propia red Wi-Fi
const IPAddress AP_SUBNET(255, 255, 255, 0); // máscara de subred

const uint32_t SERIAL_BAUD = 115200; // velocidad del UART
const uint16_t UDP_PORT = 4210;      // puerto local donde escucha el ESP

// ---- Radio ----
// Potencia máxima de emisión del Wi-Fi, en dBm (rango 0.0 - 20.5).
const float WIFI_TX_POWER_DBM = 15.0f;

// Modo PHY: 11N admite b/g/n. 11G puede dar más compatibilidad con algún
// cliente antiguo a costa de velocidad.
const WiFiPhyMode_t WIFI_PHY_MODE = WIFI_PHY_MODE_11N;

// Sin modem sleep: es un puente y se prioriza la latencia sobre el consumo.
// Con sleep, el módulo puede tardar en atender el tráfico UDP.
const WiFiSleepType_t WIFI_SLEEP_MODE = WIFI_NONE_SLEEP;

// Destino de los datos que llegan por RX.
// Vacío ("") = responder al último equipo que haya enviado un paquete.
// Con IP fija, p. ej. "192.168.33.2", se envía siempre a ese destino.
const char *REMOTE_IP = "";
const uint16_t REMOTE_PORT = 4210;

// LED azul del ESP-01S (GPIO2, activo en bajo: LOW = encendido)
const uint8_t LED_PIN = 2;

const size_t BUF_SIZE = 512; // tamaño máximo de cada paquete UDP saliente
const uint32_t IDLE_MS = 5;  // pausa en RX tras la cual se envía lo acumulado
// -----------------------

WiFiUDP udp;
uint8_t buf[BUF_SIZE];
size_t len = 0;
uint32_t lastRx = 0;

IPAddress peerIp;
uint16_t peerPort = 0;
bool hasPeer = false;
bool fixedPeer = false;

uint8_t stations = 0;

// LED de estado del ESP-01S (GPIO2, activo en bajo).
//
// Sin equipos conectados: 2 destellos rápidos por segundo (80 ms encendido),
// así se ve que el módulo está alimentado y esperando.
//
// Con algún equipo conectado: encendido fijo.
// Con datos pasando (en cualquier sentido): parpadeo rápido de frecuencia fija.
//
// El parpadeo por datos no va disparado por cada byte ni se mezcla con el
// estado base: mientras haya enlace activo y tráfico (datos en cualquier
// sentido en los últimos ACTIVITY_HOLD_MS), el LED se queda encendido y se
// apaga una fracción breve de cada ciclo, en bucle. Sin enlace activo no se
// muestra ese parpadeo: se queda en el estado base (2 destellos/s esperando).

const uint32_t ACTIVITY_HOLD_MS = 500;        // se considera "hay datos" tras el último
const uint32_t TRAFFIC_BLINK_OFF_MS = 100;    // fracción apagada de cada ciclo
const uint32_t TRAFFIC_BLINK_PERIOD_MS = 1000; // duración del ciclo (1 Hz)

bool activityPending = false;
bool trafficActive = false;
uint32_t lastActivityMs = 0;
uint32_t trafficStartMs = 0;

// --- Detección de presencia por ARP ---
const uint32_t PROBE_INTERVAL_MS = 5000; // cada cuánto se comprueba el enlace
const uint32_t PROBE_WAIT_MS = 1000;      // espera a la respuesta ARP
const uint32_t LINK_GRACE_MS = 3000;     // margen antes de darlo por caído
const size_t MAX_CANDIDATES = 8;
const uint8_t PROBE_MAX_FAILS = 3;       // sondeos sin respuesta antes de descartar
const uint32_t PROBE_RESUME_MS = 60000;  // cuándo se reintenta un descartado

struct netif *apNetif()
{
  for (struct netif *n = netif_list; n != nullptr; n = n->next)
    if (n->num == SOFTAP_IF)
      return n;

  // Respaldo: localizar la interfaz por la IP del AP.
  ip4_addr_t want;
  IP4_ADDR(&want, AP_IP[0], AP_IP[1], AP_IP[2], AP_IP[3]);
  for (struct netif *n = netif_list; n != nullptr; n = n->next)
    if (ip4_addr_cmp(ip_2_ip4(&n->ip_addr), &want))
      return n;
  return nullptr;
}

bool arpEntryExists(struct netif *n, const ip4_addr_t *ip)
{
  for (size_t i = 0; i < ARP_TABLE_SIZE; i++)
  {
    ip4_addr_t *eip;
    struct netif *en;
    struct eth_addr *eeth;
    if (etharp_get_entry(i, &eip, &en, &eeth) == 1 && en == n && ip4_addr_cmp(eip, ip))
      return true;
  }
  return false;
}

void addCandidate(ip4_addr_t *list, size_t &count, const ip4_addr_t *ip)
{
  if (count >= MAX_CANDIDATES || ip4_addr_isany_val(*ip))
    return;
  for (size_t i = 0; i < count; i++)
    if (ip4_addr_cmp(&list[i], ip))
      return;
  list[count++] = *ip;
}

size_t collectCandidates(ip4_addr_t *list)
{
  size_t count = 0;
  struct netif *n = apNetif();
  if (!n)
    return 0;

  // Entradas ARP actuales de la interfaz AP. El PC suele aparecer aquí en
  // cuanto le llega algo de telemetría.
  for (size_t i = 0; i < ARP_TABLE_SIZE; i++)
  {
    ip4_addr_t *eip;
    struct netif *en;
    struct eth_addr *eeth;
    if (etharp_get_entry(i, &eip, &en, &eeth) == 1 && en == n)
      addCandidate(list, count, eip);
  }

  // Último equipo que nos mandó UDP.
  if (hasPeer)
  {
    ip4_addr_t ip;
    IP4_ADDR(&ip, peerIp[0], peerIp[1], peerIp[2], peerIp[3]);
    addCandidate(list, count, &ip);
  }

  // Estaciones que conoce el SDK y su IP asignada por DHCP.
  struct station_info *si = wifi_softap_get_station_info();
  for (struct station_info *s = si; s != nullptr && count < MAX_CANDIDATES; s = STAILQ_NEXT(s, next))
  {
    ip4_addr_t ip;
    ip4_addr_set_u32(&ip, s->ip.addr);
    addCandidate(list, count, &ip);
  }
  if (si)
    wifi_softap_free_station_info();

  return count;
}

bool linkAlive = false;
bool everAlive = false;
uint32_t lastAliveMs = 0;
bool probeWaiting = false;
uint32_t probeStart = 0;
uint32_t lastProbeMs = 0;

struct ProbeTarget
{
  ip4_addr_t ip;
  uint8_t fails;      // sondeos seguidos sin entrada ARP
  bool deferred;      // descartado temporalmente por no responder
  uint32_t resumeAt;  // instante en que se vuelve a probar
};

ProbeTarget probeTargets[MAX_CANDIDATES];
size_t probeTargetCount = 0;

void probeLink(uint32_t now)
{
  struct netif *n = apNetif();
  if (!n)
  {
    linkAlive = false;
    return;
  }

  if (probeWaiting)
  {
    if ((now - probeStart) < PROBE_WAIT_MS)
      return;
    probeWaiting = false;

    bool alive = false;
    for (size_t i = 0; i < probeTargetCount; i++)
    {
      ProbeTarget &c = probeTargets[i];
      if (arpEntryExists(n, &c.ip))
      {
        alive = true;
        c.fails = 0;
        c.deferred = false;
      }
      else if (!c.deferred && ++c.fails >= PROBE_MAX_FAILS)
      {
        // No contesta: se deja de sondear una temporada.
        c.deferred = true;
        c.resumeAt = now + PROBE_RESUME_MS;
      }
    }
    linkAlive = alive;
    if (alive)
    {
      everAlive = true;
      lastAliveMs = now;
    }
    lastProbeMs = now;
    return;
  }

  if ((now - lastProbeMs) < PROBE_INTERVAL_MS)
    return;
  lastProbeMs = now;

  // Se recogen las IPs de los equipos a comprobar.
  ip4_addr_t fresh[MAX_CANDIDATES];
  size_t freshCount = collectCandidates(fresh);
  if (freshCount == 0)
  {
    probeTargetCount = 0;
    linkAlive = false;
    return;
  }

  // Se conserva el estado de los candidatos que siguen apareciendo; los que ya
  // no aparecen dejan de sondearse.
  ProbeTarget merged[MAX_CANDIDATES];
  size_t mergedCount = 0;
  for (size_t i = 0; i < freshCount; i++)
  {
    merged[mergedCount].ip = fresh[i];
    merged[mergedCount].fails = 0;
    merged[mergedCount].deferred = false;
    merged[mergedCount].resumeAt = 0;
    for (size_t j = 0; j < probeTargetCount; j++)
      if (ip4_addr_cmp(&probeTargets[j].ip, &fresh[i]))
      {
        merged[mergedCount].fails = probeTargets[j].fails;
        merged[mergedCount].deferred = probeTargets[j].deferred;
        merged[mergedCount].resumeAt = probeTargets[j].resumeAt;
        break;
      }
    mergedCount++;
  }
  for (size_t i = 0; i < mergedCount; i++)
    probeTargets[i] = merged[i];
  probeTargetCount = mergedCount;

  // Se pregunta por cada candidato activo. La respuesta del equipo refresca (o
  // crea) su entrada ARP; no se vacía la caché para no forzar un re-ARP
  // general. Los candidatos descartados se reintentan pasado un tiempo.
  for (size_t i = 0; i < probeTargetCount; i++)
  {
    ProbeTarget &c = probeTargets[i];
    if (c.deferred)
    {
      if ((int32_t)(now - c.resumeAt) < 0)
        continue;
      c.deferred = false;
      c.fails = 0;
    }
    etharp_request(n, &c.ip);
  }
  probeWaiting = true;
  probeStart = now;
}

void onStationConnected(const WiFiEventSoftAPModeStationConnected &)
{
  if (stations < 255)
    stations++;
  // Un equipo nuevo puede usar una IP descartada antes: reintentar todas.
  for (size_t i = 0; i < probeTargetCount; i++)
  {
    probeTargets[i].fails = 0;
    probeTargets[i].deferred = false;
    probeTargets[i].resumeAt = 0;
  }
  lastProbeMs = 0; // comprobar el enlace cuanto antes
}

void onStationDisconnected(const WiFiEventSoftAPModeStationDisconnected &)
{
  if (stations > 0)
    stations--;
  if (stations == 0)
  {
    // Desconexión limpia: no hace falta esperar a que falle el ARP.
    linkAlive = false;
    everAlive = false;
    lastAliveMs = 0;
    if (!fixedPeer)
      hasPeer = false;
  }
}

bool clientPresent()
{
  return linkAlive || (everAlive && (millis() - lastAliveMs) < LINK_GRACE_MS);
}

void updateLed()
{
  uint32_t now = millis();
  probeLink(now);

  bool present = clientPresent();

  if (activityPending)
  {
    activityPending = false;
    // Solo cuenta la actividad si hay enlace activo; si no, se ignora.
    if (present)
      lastActivityMs = now;
  }

  uint32_t t = now % 1000;
  bool waiting = (t < 80) || (t >= 160 && t < 240); // 2 destellos por segundo
  bool base = present || waiting;

  bool on = base;
  if (!present)
  {
    trafficActive = false;
  }
  else if ((now - lastActivityMs) < ACTIVITY_HOLD_MS)
  {
    if (!trafficActive)
    {
      trafficActive = true;
      trafficStartMs = now;
    }
    // Patrón con fase fija desde que empezó el tráfico: LED encendido la mayor
    // parte del ciclo y apagado TRAFFIC_BLINK_OFF_MS. No depende del ritmo de
    // llegada de los datos ni del estado base.
    uint32_t phase = (now - trafficStartMs) % TRAFFIC_BLINK_PERIOD_MS;
    on = phase < (TRAFFIC_BLINK_PERIOD_MS - TRAFFIC_BLINK_OFF_MS);
  }
  else
  {
    trafficActive = false;
  }

  digitalWrite(LED_PIN, on ? LOW : HIGH);
}

void activity()
{
  activityPending = true;
}

void flushToUdp()
{
  if (len == 0)
    return;
  if (hasPeer)
  {
    udp.beginPacket(peerIp, peerPort);
    udp.write(buf, len);
    udp.endPacket();
  }
  len = 0;
}

void setup()
{
  Serial.begin(SERIAL_BAUD);

  pinMode(LED_PIN, OUTPUT);
  digitalWrite(LED_PIN, HIGH); // apagado
  // El puerto serie es el enlace con el STM32: nada de mensajes del SDK.
  Serial.setDebugOutput(false);
  WiFi.onSoftAPModeStationConnected(onStationConnected);
  WiFi.onSoftAPModeStationDisconnected(onStationDisconnected);

  WiFi.persistent(false);
  WiFi.mode(WIFI_AP);
  WiFi.setOutputPower(WIFI_TX_POWER_DBM);
  WiFi.setPhyMode(WIFI_PHY_MODE);
  WiFi.setSleepMode(WIFI_SLEEP_MODE);
  WiFi.softAPConfig(AP_IP, AP_IP, AP_SUBNET);
  WiFi.softAP(AP_SSID, AP_PASS, AP_CHANNEL, false, AP_MAX_CONN);

  udp.begin(UDP_PORT);

  if (REMOTE_IP[0] != '\0' && peerIp.fromString(REMOTE_IP))
  {
    peerPort = REMOTE_PORT;
    hasPeer = true;
    fixedPeer = true;
  }
}

void loop()
{
  // UDP -> serie
  int n = udp.parsePacket();
  if (n > 0)
  {
    activity();
    if (!fixedPeer)
    {
      peerIp = udp.remoteIP();
      peerPort = udp.remotePort();
      hasPeer = true;
    }
    uint8_t tmp[256];
    while (n > 0)
    {
      int r = udp.read(tmp, min(n, (int)sizeof(tmp)));
      if (r <= 0)
        break;
      Serial.write(tmp, r);
      n -= r;
    }
  }

  // serie -> UDP
  while (Serial.available())
  {
    buf[len++] = (uint8_t)Serial.read();
    lastRx = millis();
    activity();
    if (len >= BUF_SIZE)
      flushToUdp();
  }
  if (len > 0 && (millis() - lastRx) >= IDLE_MS)
  {
    flushToUdp();
  }

  updateLed();
}