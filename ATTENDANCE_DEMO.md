# QR attendance demo

This local demo runs PostgreSQL, Redis 7, the Drogon API, and the React UI in a separate Compose stack. It uses isolated host ports `5433` and `6380`, so it does not connect to a PostgreSQL service already using port `5432`. The browser UI is served on port `8080`. It has its own persistent volumes and does not change the benchmark Compose stack.

## Start the demo

Requirements: Docker Desktop with its Linux engine running, Node.js 22.12 or newer, and npm.

From PowerShell:

```powershell
cd "C:\Users\ilawa\Documents\SEN 322 Project\sen_322"
Copy-Item .env.example .env
$bytes = New-Object byte[] 32
$rng = [System.Security.Cryptography.RandomNumberGenerator]::Create()
$rng.GetBytes($bytes)
$secret = [Convert]::ToBase64String($bytes).TrimEnd('=').Replace('+', '-').Replace('/', '_')
@("JWT_SECRET=$secret", "REG_MODE=direct") | Set-Content .env
$rng.Dispose()

cd web
npm ci
npm run build
cd ..
docker compose -f docker-compose.attendance.yml up --build -d
docker compose -f docker-compose.attendance.yml ps
```

`docker compose up --build` may take several minutes the first time because it builds Drogon and Redis++. PostgreSQL runs in its own named Docker volume, seeded with a dedicated lecturer, student, and course for this demo.

Open [http://localhost:8080](http://localhost:8080). Sign in with the local demo lecturer:

- Email: `lecturer@attendance.local`
- Password: `attendance-demo-2026`

Select **QRDEMO** and start a session. The screen refreshes the QR before its 20-second expiry. A student scans it with the phone's built-in camera, then enters:

- Student ID: `DEMO0001`
- Full name: `Demo Student`

The phone must be able to reach the computer running the UI. For a phone test, open the lecturer page using the computer's LAN IP (for example `http://192.168.1.20:8080`) instead of `localhost`, and ensure the computer firewall allows port `8080` on the private network. Both devices should be on the same trusted Wi-Fi. The page itself does not access the camera; the phone camera opens the QR's check-in link.

Check service health and recent API logs:

```powershell
docker compose -f docker-compose.attendance.yml ps
docker compose -f docker-compose.attendance.yml logs --tail 100 api
docker compose -f docker-compose.attendance.yml exec redis redis-cli ping
```

## Stop and reset

Stop containers while preserving the database and Redis volumes:

```powershell
docker compose -f docker-compose.attendance.yml down
```

**Destructive:** to delete this demo's database and Redis data too, run `docker compose -f docker-compose.attendance.yml down -v`. This only targets the attendance demo volumes. Demo credentials and the seeded roster are for local testing only, not production.

## Frontend development

Start the demo's `postgres`, `redis`, and `api` services first, then run the Vite UI from `web`:

```powershell
docker compose -f docker-compose.attendance.yml up --build -d postgres redis api
cd web
npm run dev
```

Vite proxies `/api` requests to the Drogon service. The lecturer screen is at `/`; the public student form is `/check-in`. For the phone scan flow in development, open the Vite URL using the computer's LAN IP and port `5173`. For the built static UI, rerun `npm run build`; the attendance Compose stack serves `web/dist` through Nginx.

## API sequence

The lecturer signs in, loads only courses assigned to their account, opens an attendance session, and requests a QR token every 15 seconds. The QR links to `/check-in?session_id=…&qr_token=…`. On page load, the student page exchanges the short-lived QR token for a one-time five-minute challenge; submitting the ID and name records one row in the existing `attendance` table. See [api_contract.md](./api_contract.md) for request and response details.

The attendance demo uses its own fresh volume and runs the schema, student-ID migration, and demo roster on first startup. The regular benchmark seed in `sql/seed.sql` truncates tables; do not run it against data you want to retain.
