#!/bin/bash
# Käännä Pakkanen-backend. Vaatii: g++, libsqlite3-dev
# Asenna riippuvuudet Ubuntu/Debianilla: sudo apt install g++ libsqlite3-dev
set -e
cd "$(dirname "$0")"
echo "Käännetään pakkanen-server..."
g++ -std=c++17 -O2 -pthread main.cpp -o pakkanen-server -lsqlite3
echo "Valmis."
echo
echo "Käynnistys ilman API-avainta (ei suositella jos avaat palvelimen internetiin):"
echo "  ./pakkanen-server pakkanen.db 8080"
echo
echo "Käynnistys API-avaimella (suositeltu):"
echo "  ./pakkanen-server pakkanen.db 8080 <oma-salainen-avain> https://ink1nos.github.io"
