#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
port=${PORT:-9090}
mkdir -p logs
dir=$(mktemp -d logs/demo.XXXXXX)
echo "Logs: $dir"
./fly_udp_server --bind 127.0.0.1 --port "$port" --startup-ms 1200 \
    --scenario "${SCENARIO:-scenarios/demo.txt}" --delay "${DELAY:-100}" > "$dir/server.log" &
server=$!
clients=""

cleanup() {
    kill "$server" $clients 2>/dev/null || true
    wait || true
}

trap cleanup EXIT
trap 'exit 130' INT TERM
while [ ! -s "$dir/server.log" ]; do
    kill -0 "$server" 2>/dev/null || exit 1
    sleep 0.05
done

for role in orders dispatcher drones stations; do
    ./fly_udp_client --host 127.0.0.1 --port "$port" --role "$role" > "$dir/$role.log" &
    clients="$clients $!"
done
./fly_udp_observer --host 127.0.0.1 --port "$port" > "$dir/observer.log" &
clients="$clients $!"
./fly_udp_observer --host 127.0.0.1 --port "$port" --map
wait "$server"
for pid in $clients; do wait "$pid"; done
trap - EXIT
sed -n '/=== SIMULATION STATISTICS ===/,$p' "$dir/server.log"
echo "Logs: $dir"
