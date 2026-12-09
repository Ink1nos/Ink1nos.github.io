# Pakkanen v2 — pakastimet + tuotteet, käyttöönotto omalla koneella

## Mikä muuttui

- NFC-tägi edustaa nyt **pakastinta** (ei yksittäistä tuotetta). Skannaamalla tunnetun tägin avautuu sen pakastimen sisältö. Tuntemattoman tägin kohdalla sovellus pyytää nimeämään uuden pakastimen.
- Pakastimen sisällä voit lisätä tuotteita. Jos lisäät tuotteen jolla on sama nimi (kirjainkoosta riippumatta) ja sama yksikkö kuin jo olemassa olevalla rivillä samassa pakastimessa, **määrä kasvaa automaattisesti** sen sijaan että syntyisi kaksi riviä.
- Tuotteilla on **alakategoria** (esim. Liha → paahtopaisti, ulkopaisti, jauheliha). Kenttä on vapaa teksti, mutta lomake ehdottaa yleisiä vaihtoehtoja kategorian mukaan. Eri alakategoriat pysyvät eri riveinä, ja sama alakategoria + nimi + yksikkö kasvattaa määrää. Pakastimen näkymässä kategoriasuodattimen alle ilmestyy alakategoriasuodatin.
- Lisätty yksinkertainen **API-avain-suojaus**, koska backend on tarkoitus julkaista internetiin Cloudflare Tunnelin kautta.

## 1. Käännä ja käynnistä backend

Vaatii: `g++` (C++17) ja `libsqlite3-dev`.

**Linux (Ubuntu/Debian):**
```bash
sudo apt install g++ libsqlite3-dev
cd pakkanen-backend
chmod +x build.sh
./build.sh
```

**Käynnistys (suositeltu, API-avaimella):**
```bash
./pakkanen-server pakkanen.db 8080 "keksi-tahan-pitka-satunnainen-avain" "https://ink1nos.github.io"
```
Parametrit järjestyksessä: tietokantatiedosto, portti, API-avain, sallittu origin (frontendisi osoite — rajoittaa kuka selaimessa saa kutsua API:a).

Jos jätät API-avaimen tyhjäksi (`./pakkanen-server pakkanen.db 8080`), auth on pois päältä — käytä tätä vain paikallisessa testauksessa, ei kun palvelin on julkaistu Cloudflare Tunnelin kautta.

**Windows:** helpoin reitti on WSL (Windows Subsystem for Linux) — asenna Ubuntu WSL:stä ja seuraa Linux-ohjeita yllä.

**macOS:**
```bash
brew install sqlite3
g++ -std=c++17 -O2 -pthread main.cpp -o pakkanen-server -lsqlite3 -I/opt/homebrew/include -L/opt/homebrew/lib
./pakkanen-server pakkanen.db 8080 "oma-avain" "https://ink1nos.github.io"
```

Testaa toimiiko:
```bash
curl http://localhost:8080/api/health
```

## 2. Julkaise HTTPS:n yli (Cloudflare Tunnel)

```bash
curl -L --output cloudflared.deb https://github.com/cloudflare/cloudflared/releases/latest/download/cloudflared-linux-amd64.deb
sudo dpkg -i cloudflared.deb
cloudflared tunnel --url http://localhost:8080
```
Komento tulostaa osoitteen `https://jokin-nimi.trycloudflare.com`. Pysyvämpää osoitetta varten: luo ilmainen Cloudflare-tili ja nimetty tunneli (`cloudflared tunnel create pakkanen`) — kerron ohjeet jos haluat tämän.

## 3. Aseta osoite ja API-avain sovellukseen

1. Avaa `index.html` Chromella puhelimessa (GitHubiin viedyn version kautta).
2. Paina **⚙ Palvelin**.
3. Liitä Cloudflare-osoite ja sama API-avain jonka annoit palvelimen käynnistyksessä.
4. **Tallenna ja testaa.**

## 4. Käyttö

1. Näytä uutta tägiä puhelimelle → sovellus pyytää nimeämään pakastimen (esim. "Kellarin pakastin").
2. Pakastimen sisällä paina **+** lisätäksesi tuotteen: nimi, määrä, yksikkö, kategoria (Liha/Kala/Marja/Sieni/Kasvis/…), pakastuspäivä, käytä ennen -päivä.
3. Kun lisäät myöhemmin lisää samaa tuotetta samalla yksiköllä, määrä kasvaa automaattisesti — saat vahvistuksen ruudulle.
4. Tuotetta napauttamalla voit muokata määrää suoraan (esim. kun otat osan käyttöön) tai poistaa sen kokonaan.
5. Kotinäkymässä näet kaikki rekisteröidyt pakastimet ilman että tarvitsee skannata uudelleen — voit avata minkä tahansa niistä listalta.

## Turvallisuushuomiot

- **API-avain on pakollinen jos julkaiset palvelimen internetiin.** Ilman sitä kuka tahansa joka löytää Cloudflare-osoitteesi voi lukea/muokata/poistaa koko sisällön.
- Backend rajoittaa CORS:n antamaasi origin-osoitteeseen (`https://ink1nos.github.io`) — muut sivustot eivät voi kutsua API:a selaimesta, vaikka niillä olisikin osoite ja avain.
- Cloudflare Tunnel ei avaa portteja reitittimestäsi eikä altista konettasi suoralle internet-skannaukselle.
- Tietokanta (`pakkanen.db`) on yksi tiedosto — varmuuskopiointi on sen kopiointia. Ei sisällä mitään erityisen arkaluonteista (vain ruokatarvikkeiden nimiä ja määriä), mutta pidä API-avain silti salassa.

## Pidä backend käynnissä taustalla (valinnainen)

```ini
# /etc/systemd/system/pakkanen.service
[Unit]
Description=Pakkanen backend
After=network.target

[Service]
ExecStart=/polku/pakkanen-backend/pakkanen-server /polku/pakkanen.db 8080 oma-avain https://ink1nos.github.io
Restart=always
User=sinun-kayttajanimesi

[Install]
WantedBy=multi-user.target
```
Käyttöönotto: `sudo systemctl enable --now pakkanen`
