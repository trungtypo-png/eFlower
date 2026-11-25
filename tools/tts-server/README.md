# WitchHunt Metalio TTS Server (Oracle VPS)

Server Python nhẹ chạy **Edge-TTS** + **FFmpeg**, xuất âm thanh **16 kHz mono IMA ADPCM WAV** (nén 4:1, chỉ ~8 KB/s — nhanh gấp 4 lần PCM và tiết kiệm Wi-Fi/pin cho ESP32-S31).

---

## 1. Mở port trên Oracle Cloud Console (bắt buộc)
Oracle Cloud chặn mọi port ngoài 22 ở lớp VCN, nên trước tiên bạn mở port `8765`:
1. Vào **Oracle Cloud Console** → **Networking** → **Virtual Cloud Networks** → chọn VCN của VPS.
2. Chọn **Security Lists** → **Default Security List** → **Add Ingress Rules**.
3. Điền:
   - **Source CIDR**: `0.0.0.0/0`
   - **IP Protocol**: `TCP`
   - **Destination Port Range**: `8765`
4. Bấm **Add Ingress Rules**.

---

## 2. Cài đặt trên VPS (Ubuntu / Debian — ARM64 hoặc AMD64)
Copy thư mục `tools/tts-server` lên VPS (hoặc `scp`), sau đó chạy:

```bash
chmod +x install-oracle-vps.sh
sudo bash install-oracle-vps.sh
```

Script sẽ tự động:
- Cài `python3-venv` và `ffmpeg`.
- Tạo môi trường tại `/opt/witchhunt-tts` và cache đĩa tối đa 500 MB tại `/var/cache/witchhunt-tts`.
- Sinh `TTS_API_KEY` ngẫu nhiên lưu trong `/etc/witchhunt-tts.env`.
- Bật systemd service `witchhunt-tts` (tự khởi động lại nếu reboot VPS).
- Mở port `8765/tcp` trên firewall Ubuntu/iptables.

Cuối script sẽ in ra **Server URL** (`http://<IP-VPS>:8765`) và **API Key**.

---

## 3. Kiểm tra nhanh
```bash
curl -fsS http://<IP-VPS>:8765/health
```
Thử tạo file WAV:
```bash
curl -fsS -X POST http://<IP-VPS>:8765/tts \
  -H "Authorization: Bearer <API_KEY>" \
  -H "Content-Type: application/json" \
  -d '{"text":"Xin chào, đây là giọng đọc thử trên Metalio.","voice":"vi-VN-HoaiMyNeural"}' \
  -o test.wav
```

---

## 4. Tùy chọn HTTPS (khuyên dùng nếu muốn bảo mật API Key)
Nếu bạn có domain trỏ vào VPS, cài Caddy rồi reverse proxy tới `127.0.0.1:8765`:
```text
tts.ten-mien-cua-ban.com {
    reverse_proxy 127.0.0.1:8765
}
```
Trên máy đọc sách Metalio chỉ cần nhập `https://tts.ten-mien-cua-ban.com` (không có dấu `/` ở cuối).
