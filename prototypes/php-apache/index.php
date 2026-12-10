<?php
declare(strict_types=1);

header('Content-Type: application/json');

$JWT_SECRET = getenv('JWT_SECRET') ?: 'sen322-dev-secret-change-me';
$PG_DSN = 'pgsql:host=127.0.0.1;port=5432;dbname=sen322';
$PG_USER = 'sen322';
$PG_PASS = 'sen322pass';

function json_out(int $status, array $data): void {
    http_response_code($status);
    echo json_encode($data);
    exit;
}

function b64url_encode(string $data): string {
    return rtrim(strtr(base64_encode($data), '+/', '-_'), '=');
}

function b64url_decode(string $data): string {
    $pad = strlen($data) % 4;
    if ($pad) $data .= str_repeat('=', 4 - $pad);
    return base64_decode(strtr($data, '-_', '+/'));
}

function verify_jwt(string $secret): ?array {
    $hdr = $_SERVER['HTTP_AUTHORIZATION'] ?? $_SERVER['REDIRECT_HTTP_AUTHORIZATION'] ?? '';
    if ($hdr === '' && function_exists('apache_request_headers')) {
        $hdrs = apache_request_headers();
        $hdr = $hdrs['Authorization'] ?? $hdrs['authorization'] ?? '';
    }
    if (!str_starts_with($hdr, 'Bearer ')) return null;
    $parts = explode('.', substr($hdr, 7));
    if (count($parts) !== 3) return null;
    $expected = b64url_encode(hash_hmac('sha256', $parts[0] . '.' . $parts[1], $secret, true));
    if (!hash_equals($expected, $parts[2])) return null;
    $payload = json_decode(b64url_decode($parts[1]), true);
    if (!is_array($payload) || !isset($payload['sub'], $payload['role'], $payload['exp'])) return null;
    if ((int)$payload['exp'] < time()) return null;
    return $payload;
}

function uuidv4(): string {
    $b = random_bytes(16);
    $b[6] = chr((ord($b[6]) & 0x0f) | 0x40);
    $b[8] = chr((ord($b[8]) & 0x3f) | 0x80);
    return vsprintf('%s%s-%s-%s-%s-%s%s%s', str_split(bin2hex($b), 4));
}

$method = $_SERVER['REQUEST_METHOD'] ?? 'GET';
$path = parse_url($_SERVER['REQUEST_URI'] ?? '/', PHP_URL_PATH);

if ($method === 'GET' && $path === '/health') {
    json_out(200, ['status' => 'ok', 'reg_mode' => 'direct', 'framework' => 'php-apache']);
}

try {
    // Classic synchronous PHP-Apache: new PDO connection per request
    $pdo = new PDO($PG_DSN, $PG_USER, $PG_PASS, [
        PDO::ATTR_ERRMODE => PDO::ERRMODE_EXCEPTION,
        PDO::ATTR_DEFAULT_FETCH_MODE => PDO::FETCH_ASSOC,
    ]);
} catch (Throwable $e) {
    json_out(503, ['error' => 'db_connect_error', 'message' => $e->getMessage()]);
}

if ($method === 'GET' && $path === '/api/v1/courses') {
    if (!verify_jwt($JWT_SECRET)) json_out(401, ['error' => 'unauthorized', 'message' => 'Invalid token']);
    $rows = $pdo->query('SELECT id::text, code, title, units, capacity, seats_taken FROM courses ORDER BY code')->fetchAll();
    json_out(200, $rows);
}

if ($method === 'POST' && preg_match('#^/api/v1/courses/([^/]+)/register$#', $path, $m)) {
    $claims = verify_jwt($JWT_SECRET);
    if (!$claims) json_out(401, ['error' => 'unauthorized', 'message' => 'Invalid token']);
    if ($claims['role'] !== 'student') json_out(403, ['error' => 'forbidden', 'message' => 'Students only']);

    $course_id = $m[1];
    $student_id = $claims['sub'];
    $body = json_decode(file_get_contents('php://input') ?: '{}', true);
    $req_id = (is_array($body) && !empty($body['request_id'])) ? (string)$body['request_id'] : uuidv4();

    $sql = <<<'SQL'
WITH course_check AS (
    SELECT id, capacity, seats_taken FROM courses WHERE id = CAST(? AS uuid)
),
already AS (
    SELECT 1 FROM enrollments WHERE course_id = CAST(? AS uuid) AND student_id = CAST(? AS uuid)
),
seat AS (
    UPDATE courses
    SET seats_taken = seats_taken + 1
    WHERE id = CAST(? AS uuid) AND seats_taken < capacity AND NOT EXISTS (SELECT 1 FROM already)
    RETURNING id
),
ins AS (
    INSERT INTO enrollments (course_id, student_id, request_id)
    SELECT id, CAST(? AS uuid), CAST(? AS uuid) FROM seat
    ON CONFLICT DO NOTHING
    RETURNING id::text
)
SELECT
    EXISTS (SELECT 1 FROM course_check) AS course_exists,
    EXISTS (SELECT 1 FROM already) AS already_enrolled,
    (SELECT id FROM ins LIMIT 1) AS enrollment_id
SQL;

    try {
        $stmt = $pdo->prepare($sql);
        $stmt->execute([$course_id, $course_id, $student_id, $course_id, $student_id, $req_id]);
        $row = $stmt->fetch();
    } catch (Throwable $e) {
        json_out(500, ['error' => 'db_error', 'message' => $e->getMessage()]);
    }

    if (!$row['course_exists']) json_out(404, ['error' => 'course_not_found', 'message' => 'Course not found']);
    if ($row['already_enrolled']) json_out(409, ['error' => 'already_enrolled', 'message' => 'Already enrolled']);
    if ($row['enrollment_id'] === null) json_out(409, ['error' => 'course_full', 'message' => 'Course full']);

    json_out(201, ['status' => 'enrolled', 'enrollment_id' => $row['enrollment_id'], 'course_id' => $course_id]);
}

json_out(404, ['error' => 'not_found', 'message' => 'Route not found']);
