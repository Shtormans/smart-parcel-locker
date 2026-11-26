import asyncio
import json
import os
from pathlib import Path
from datetime import datetime, timezone

import redis.asyncio as redis
import websockets
import jwt


def read_env_file() -> None:
    """Load the small existing .env file without adding another dependency."""
    env_path = Path(__file__).resolve().parent / ".env"
    if not env_path.exists():
        return
    with env_path.open(encoding="utf-8-sig") as env_file:
        for line in env_file:
            line = line.strip()
            if line and not line.startswith("#") and "=" in line:
                key, value = line.split("=", 1)
                os.environ.setdefault(key.strip(), value.strip().strip('"').strip("'"))


read_env_file()

HOST = os.getenv("HOST", "0.0.0.0")
PORT = int(os.getenv("PORT", "8080"))
REDIS_URL = os.getenv("REDIS_URL", os.getenv("redis_url", "redis://localhost:6379"))
JWT_SECRET = os.getenv("JWT_SECRET")

if not JWT_SECRET:
    raise RuntimeError("JWT_SECRET must be set in .env")

connected_devices: dict[str, object] = {}
redis_client = redis.from_url(REDIS_URL, decode_responses=True)


def device_key(device_id: str) -> str:
    return f"device:{device_id}"


def doors_key(device_id: str) -> str:
    return f"device:{device_id}:doors"


def read_jwt(token: str) -> dict:
    """Verify and read an HS256 JWT using JWT_SECRET from .env."""
    try:
        claims = jwt.decode(token, JWT_SECRET, algorithms=["HS256"])
    except jwt.PyJWTError as error:
        raise ValueError("Invalid JWT") from error

    if not isinstance(claims, dict):
        raise ValueError("JWT payload must be a JSON object")
    return claims


async def set_status(device_id: str, status: str) -> None:
    await redis_client.hset(
        device_key(device_id),
        mapping={
            "status": status,
            "updated_at": datetime.now(timezone.utc).isoformat(),
        },
    )


async def send_open_door(websocket, door_index: int) -> None:
    payload = json.dumps({"cmd": 0, "params": {"door_index": door_index}})
    await websocket.send(payload)
    print(f"[--> ESP32]: {payload}")


async def handle_jwt(device_id: str, websocket, token: str) -> None:
    claims = read_jwt(token)
    user_role = claims.get("user_role")
    user_id = claims.get("user_id")
    parcel_id = claims.get("parcel_id")

    if not user_id:
        raise ValueError("JWT must contain user_id")
    if not parcel_id:
        raise ValueError("JWT must contain parcel_id")

    if user_role == "WORKER":
        door_index = claims.get("door_index")
        if not isinstance(door_index, int) or door_index < 0:
            raise ValueError("WORKER JWT must contain a non-negative integer door_index")

        await redis_client.hset(doors_key(device_id), str(door_index), str(parcel_id))
        await send_open_door(websocket, door_index)
        print(f"[+] Parcel {parcel_id} saved in {device_id}, door {door_index}")
        return

    if user_role == "USER":
        doors = await redis_client.hgetall(doors_key(device_id))
        door_index = next((int(index) for index, saved_parcel in doors.items() if saved_parcel == str(parcel_id)), None)
        if door_index is None:
            raise ValueError(f"Parcel {parcel_id} is not in device {device_id}")

        await send_open_door(websocket, door_index)
        await redis_client.hdel(doors_key(device_id), str(door_index))
        
        print(f"[+] Parcel {parcel_id} collected from {device_id}, door {door_index}")
        return

    raise ValueError("JWT user_role must be WORKER or USER")


def get_token(message: str) -> str:
    """Accept either a raw JWT or a JSON message: {\"jwt\": \"...\"}."""
    try:
        data = json.loads(message)
    except json.JSONDecodeError:
        return message
    if isinstance(data, dict) and isinstance(data.get("jwt"), str):
        return data["jwt"]
    raise ValueError("Expected a raw JWT or {\"jwt\": \"...\"}")


async def handle_client(websocket) -> None:
    client_ip = websocket.remote_address[0] if websocket.remote_address else "unknown"
    device_id = None
    print(f"\n[+] ESP32 connected from {client_ip}")

    try:
        first_message = await websocket.recv()
        try:
            first_data = json.loads(first_message)
            device_id = first_data["device_id"]
        except (json.JSONDecodeError, KeyError, TypeError):
            await websocket.send(json.dumps({"error": "First message must be {\"device_id\": \"...\"}"}))
            return

        if not isinstance(device_id, str) or not device_id.strip():
            await websocket.send(json.dumps({"error": "device_id must be a non-empty string"}))
            return

        device_id = device_id.strip()
        connected_devices[device_id] = websocket
        await set_status(device_id, "ONLINE")
        print(f"[+] Device {device_id} is ONLINE")

        async for message in websocket:
            print(f"\n[<-- {device_id}]: {message}")
            try:
                await handle_jwt(device_id, websocket, get_token(message))
            except ValueError as error:
                await websocket.send(json.dumps({"error": str(error)}))
                print(f"[!] {device_id}: {error}")
    except websockets.exceptions.ConnectionClosed:
        pass
    finally:
        if device_id:
            if connected_devices.get(device_id) is websocket:
                connected_devices.pop(device_id, None)
            await set_status(device_id, "OFFLINE")
            print(f"[-] Device {device_id} is OFFLINE")
        else:
            print(f"[-] ESP32 disconnected ({client_ip})")


async def console_input() -> None:
    loop = asyncio.get_running_loop()
    print("Commands:")
    print("  open <door_index>  -> Open this door on every connected device")
    print("  all                -> Open all doors on every connected device")
    print("  raw <json>         -> Send custom JSON to every connected device")
    print("  quit               -> Exit server\n")

    while True:
        user_input = await loop.run_in_executor(None, input, "> ")
        parts = user_input.strip().split(maxsplit=1)
        if not parts:
            continue
        if parts[0].lower() == "quit":
            return
        if parts[0].lower() == "open" and len(parts) == 2 and parts[1].isdigit():
            payload = json.dumps({"cmd": 0, "params": {"door_index": int(parts[1])}})
        elif parts[0].lower() == "all":
            payload = json.dumps({"cmd": 1})
        elif parts[0].lower() == "raw" and len(parts) == 2:
            payload = parts[1]
        else:
            print("Use: open <door_index>, all, raw <json>, or quit")
            continue

        if not connected_devices:
            print("[!] No ESP32 connected right now.")
            continue
        for device_id, socket in list(connected_devices.items()):
            try:
                await socket.send(payload)
                print(f"[--> {device_id}]: {payload}")
            except websockets.exceptions.ConnectionClosed:
                connected_devices.pop(device_id, None)


async def main() -> None:
    async with websockets.serve(handle_client, HOST, PORT):
        print(f"WebSocket test server listening on ws://{HOST}:{PORT}")
        await console_input()
    await redis_client.aclose()


if __name__ == "__main__":
    try:
        asyncio.run(main())
    except KeyboardInterrupt:
        print("\nServer stopped.")
