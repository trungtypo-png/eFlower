#!/usr/bin/env bash
set -euo pipefail

# Installer for WitchHunt Metalio TTS Server on Oracle Cloud Ubuntu/Debian VPS (ARM64/AMD64).
# Run as root or with sudo: sudo bash install-oracle-vps.sh

APP_DIR="/opt/witchhunt-tts"
CACHE_DIR="/var/cache/witchhunt-tts"
ENV_FILE="/etc/witchhunt-tts.env"
SERVICE_FILE="/etc/systemd/system/witchhunt-tts.service"
PORT="${TTS_PORT:-8765}"
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

if [[ $EUID -ne 0 ]]; then
  echo "Please run with sudo: sudo bash $0"
  exit 1
fi

echo "[1/5] Installing system packages (python3-venv, ffmpeg)..."
export DEBIAN_FRONTEND=noninteractive
apt-get update -qq
apt-get install -y -qq python3 python3-venv python3-pip ffmpeg openssl

echo "[2/5] Setting up $APP_DIR and Python virtualenv..."
mkdir -p "$APP_DIR" "$CACHE_DIR"
cp "$SCRIPT_DIR/server.py" "$APP_DIR/server.py"
cp "$SCRIPT_DIR/requirements.txt" "$APP_DIR/requirements.txt"
chmod +x "$APP_DIR/server.py"

if [[ ! -d "$APP_DIR/venv" ]]; then
  python3 -m venv "$APP_DIR/venv"
fi
"$APP_DIR/venv/bin/pip" install --quiet --upgrade pip
"$APP_DIR/venv/bin/pip" install --quiet -r "$APP_DIR/requirements.txt"

echo "[3/5] Writing environment config ($ENV_FILE)..."
if [[ -f "$ENV_FILE" ]]; then
  echo "Keeping existing $ENV_FILE"
  # shellcheck disable=SC1090
  source "$ENV_FILE"
else
  TTS_API_KEY="$(openssl rand -hex 16)"
  cat > "$ENV_FILE" <<EOF
TTS_PORT=$PORT
TTS_API_KEY=$TTS_API_KEY
TTS_DEFAULT_VOICE=vi-VN-HoaiMyNeural
TTS_CACHE_DIR=$CACHE_DIR
TTS_CACHE_MAX_MB=500
TTS_MAX_CONCURRENT=4
EOF
  chmod 600 "$ENV_FILE"
fi

echo "[4/5] Installing systemd service ($SERVICE_FILE)..."
cat > "$SERVICE_FILE" <<EOF
[Unit]
Description=WitchHunt Metalio Edge-TTS Server
After=network-online.target
Wants=network-online.target

[Service]
Type=simple
EnvironmentFile=$ENV_FILE
WorkingDirectory=$APP_DIR
ExecStart=$APP_DIR/venv/bin/python $APP_DIR/server.py
Restart=always
RestartSec=3

[Install]
WantedBy=multi-user.target
EOF

systemctl daemon-reload
systemctl enable --now witchhunt-tts.service

echo "[5/5] Opening firewall port $PORT/tcp..."
if command -v ufw >/dev/null 2>&1 && ufw status | grep -q "Status: active"; then
  ufw allow "$PORT/tcp" >/dev/null
elif command -v iptables >/dev/null 2>&1; then
  if ! iptables -C INPUT -p tcp --dport "$PORT" -j ACCEPT 2>/dev/null; then
    iptables -I INPUT -p tcp --dport "$PORT" -j ACCEPT || true
    if command -v netfilter-persistent >/dev/null 2>&1; then
      netfilter-persistent save >/dev/null || true
    fi
  fi
fi

PUBLIC_IP="$(curl -fsS --max-time 3 https://api.ipify.org 2>/dev/null || echo "<ORACLE_VPS_IP>")"
echo ""
echo "============================================================"
echo "WitchHunt TTS Server is RUNNING!"
echo "Service status : systemctl status witchhunt-tts"
echo "Server URL     : http://$PUBLIC_IP:$PORT"
echo "API Key        : ${TTS_API_KEY:-<none>}"
echo ""
echo "IMPORTANT on Oracle Cloud:"
echo "  Open TCP port $PORT in Oracle Cloud Console ->"
echo "  Networking -> VCN -> Security Lists -> Add Ingress Rule:"
echo "  Source CIDR: 0.0.0.0/0, Protocol: TCP, Dest Port: $PORT"
echo ""
echo "Quick test:"
echo "  curl -fsS http://$PUBLIC_IP:$PORT/health"
echo "  curl -fsS -X POST http://$PUBLIC_IP:$PORT/tts \\"
echo "    -H 'Authorization: Bearer ${TTS_API_KEY}' \\"
echo "    -H 'Content-Type: application/json' \\"
echo "    -d '{\"text\":\"Xin chao Metalio\",\"voice\":\"vi-VN-HoaiMyNeural\"}' -o test.wav"
echo "============================================================"
