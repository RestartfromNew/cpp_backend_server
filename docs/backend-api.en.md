# Backend API Documentation

Last updated: 2026-12-08 (iOS Noise/WebRTC integration, permissions, capture and automatic call coordination).

Chinese version: [服务器后端接口文档](backend-api.md).

> See [Section 23 (upload)](#23-upload-or-replace-the-current-avatar) and [Section 24 (download)](#24-download-an-avatar) for the avatar API. For avatar deletion and encrypted attachments, see the [file storage design](file-storage/README.md) and [attachment protocol draft](file-storage/attachment-protocol.md) (Chinese).

This document describes the HTTP and WebSocket endpoints implemented in the current source code, not a planned final design. It is based on main, Router, Handlers, authentication services, Repositories, and HTTP parsing/response code. Section 20.1 records limited device HTTP tests from user-supplied output on 2026-10-16; other endpoints are not thereby verified. A deployed executable that has not been rebuilt may behave differently from the current source.

## 1. Base URLs and General Conventions

| Scenario | Base URL | Notes |
| --- | --- | --- |
| Domain entry point (default in this document) | `https://aittelegramapi.uk` | HTTPS domain configured by the user; DNS, certificates, and proxy configuration were not verified online during this task |
| Local Windows access to WSL through Nginx | `http://localhost:8088` | Retained for local debugging, not for public clients |
| Direct access to the C++ server | `http://localhost:8081` | current server uses port `8081`; a deployed systemd binary may differ |

Append endpoint paths to the base URL, for example `https://aittelegramapi.uk/login_by_email`. There is no `/api` or `/v1` prefix. The base URL does not include `/login_by_email`; that is the login endpoint path. Existing authentication examples use the domain entry point; the PowerShell friendship examples in Section 12 use local port 8081.

- Send JSON requests with `Content-Type: application/json`. The body must be a JSON object, not an array, string, or `null`. Handlers currently parse the body without enforcing Content-Type.
- Field names are case-sensitive. Additional JSON fields are currently ignored.
- Routes match the method and path exactly. A trailing slash or query string may prevent a match; query parameters are not parsed separately.
- An unmatched method/path returns 404. The router does not currently distinguish 405 Method Not Allowed.
- Ordinary HTTP endpoints close the connection after each response and sends `Connection: close`. Nginx may use a different connection policy toward clients.
- Requests with bodies must supply a correct `Content-Length`; curl calculates it automatically. The parser does not implement chunked request bodies.
- The ordinary HTTP body limit is 1,048,576 bytes. Avatar uploads are limited to 262,144 bytes. The parser returns 413 when the declared length exceeds the limit. A proxy may reject requests first.

### Current Header Case Limitation

The parser recognizes Content-Length case-insensitively. For avatar uploads it also handles Authorization, Content-Type, and Content-Encoding case-insensitively and rejects duplicates. Some other handlers still look up the original header spelling. These spellings work for integration tests:

```http
Content-Type: application/json
Content-Length: 123
authorization: Bearer ACCESS_TOKEN
X-User-Email: alice@example.com
```

Let the client calculate `Content-Length`. For ordinary protected routes, use `authorization` or `Authorization` and the exact prefix `Bearer `.

## 2. Endpoint Overview

| Method | Path | Authentication | Current purpose |
| --- | --- | --- | --- |
| POST | `/binding_apns_token` | Required | APNs binding persistence and Redis sync; client guidance in section27 |
| GET | `/own_avatar` | Required | Query the authenticated user's avatar |
| GET | `/prekey_inventory` | Required | Available prekey inventory for an owned device; section28 |
| POST | /get_email_verification_code | Not required | Request a registration email code |
| POST | /get_reset_email_code | Not required | Request password recovery code |
| POST | /verify_reset_email_code | Not required | Verify recovery code |
| POST | /reset_passwords | Not required | Reset password |
| POST | `/register_by_email` | Not required | Register with email and password |
| GET | /check_registration_availability | Not required | Check email or username occupancy |
| POST | `/login_by_email` | Not required | Validate credentials and issue a one-use login_ticket |
| POST | `/register_device` | login_ticket | Register a device and complete login |
| POST | `/device_verification` | login_ticket | Verify an existing device and complete login |
| POST | `/revoke_device` | Required | Revoke an owned device after password verification; repeatable |
| POST | `/upload_one_time_prekeys` | Required | Upload 1–10 device one-time public keys |
| POST | `/get_one_time_prekey` | Required | Claim a friend device one-time prekey |
| POST | `/user_devices` | Required | List active devices of yourself or a friend |
| POST | `/friend_devices` | Required | Legacy alias with explicit target |
| POST | `/get_device_key_bundle` | Required | Fetch a friend device signed prekey bundle |
| POST | `/verify_access_token` | Required | Verify an Access Token and enter a protected Handler |
| GET | `/refresh_token` | Not required | Validate a Refresh Token and issue a new Access Token |
| GET | `/user` | Not required | Legacy email-based user lookup for debugging; not recommended for further integration |
| GET | `/find_user_by_username` | Required | Find a user; requires a JSON body |
| GET | `/find_user_by_email` | Required | Find a user by email; requires a JSON body |
| POST | `/request_friendship` | Required | Create a friend request |
| GET | `/fetch_unprocessed_friend_request` | Required | Fetch incoming pending requests; no body |
| POST | `/process_friendship_request` | Required | Accept, reject, or cancel a request |
| GET | `/fetch_friends` | Required | Fetch the authenticated user's friends with nullable `avatar_id`; no body |
| POST | `/upload_avatar` | Required | Upload a 512×512 JPEG and replace the current avatar |
| POST | `/get_avatar` | Required | Download a current avatar by `avatar_id` as JPEG |

`/refresh_token` is currently registered as GET and requires a JSON body. This documents the existing behavior, not a recommended design. It should be migrated to POST.

Required means a final Bearer Access Token. login_ticket means body-based ticket authentication, not a normal Bearer credential.

## 3. Common Error Format

Errors generated by `ErrorResponseMaker` use JSON:

```json
{
  "error": {
    "code": "device_not_owned",
    "message": "Device does not belong to this login"
  }
}
```

Clients should branch on HTTP status and error.code; password login is the exception and uses top-level code. A common client can read error?.code or code. Not every error has message.

### Common Request-Body Errors

These codes apply to endpoints requiring JSON bodies, but /login_by_email returns a top-level code only from its Handler. Other endpoints normally use error.code/message. HTTP parser failures before the Handler retain the common error envelope.

| HTTP status | code | message | Condition |
| --- | --- | --- | --- |
| 400 | `missing_request_body` | Request body is required | Empty request body |
| 400 | `invalid_json` | Request body must be a valid JSON object | Invalid JSON or a non-object top-level value |

### Infrastructure Errors

| HTTP status | code | Condition |
| --- | --- | --- |
| 400 | `invalid_http_request` | HTTP parser error, such as an invalid or duplicate Content-Length |
| 413 | `request_body_too_large` / `avatar_too_large` | Declared request length exceeds the route's limit |
| 404 | `route_not_found` | No matching method/path |
| 503 | `service_unavailable` | DatabaseErrorKind::Connection during request processing |
| 500 | `internal_server_error` | Unhandled database query, constraint, data-conversion error, or other standard exception |

These are the main backend application mappings. Responses generated by Nginx itself, such as 502 or 504, are not guaranteed to use this JSON format. A response is not guaranteed after a network disconnection either.

## 4. Email and Password Registration

### 4.1 Request a registration verification code

POST /get_email_verification_code is public. Send Content-Type: application/json.

~~~json
{"email":"alice@example.com"}
~~~

The server trims ordinary edge spaces, lowercases the email and validates its format and maximum length of 254 bytes. This is the same normalized email used for subsequent registration.

HTTP 200 indicates SMTP accepted the submission. Inbox delivery may take longer.

~~~json
{
  "success": true,
  "code": "verification_code_sent",
  "expires_in": 300,
  "resend_after": 60
}
~~~

| HTTP | code | Meaning |
|---|---|---|
| 400 | missing_request_body / invalid_json | Missing body or body is not a valid JSON object |
| 400 | missing_email / invalid_email | Email missing, wrong type, empty or invalid |
| 409 | email_already_exists | Email is already registered |
| 429 | too_many_requests | A registration code record was created for this normalized email less than one minute ago |
| 503 | verification_email_send_failed | SMTP setup or submission failed |
| 503 | database_unavailable | Database connection unavailable |
| 500 | verification_code_failed | Database query or another internal operation failed |

429 includes Retry-After: 60. Each request record enforces the cooldown from its creation time, including SMTP failure or uncertain submission. Start a 60-second resend countdown after success and respect the server header after 429. There is no mailbox code or digest in the response.

The generated code is a six-digit string, including possible leading zeroes. Each record expires five minutes after database insertion. expires_in describes that configured lifetime; mail delivery time reduces the remaining usable period. Default max_attempts is five per record.

### 4.2 Register using a verification code

POST `/register_by_email`

No Access Token is required.

```json
{
  "email": "alice@example.com",
  "verification_code": "482917",
  "password": "TestPass123!",
  "display_name": "Alice",
  "username": "alice_chat01"
}
```

| Field | Type | Required | Current rules |
| --- | --- | --- | --- |
| email | string | Yes | Non-empty; leading/trailing ordinary spaces are removed, then the value is lowercased and checked against the email regex |
| password | string | Yes | After trimming ordinary spaces, ASCII test inputs must be 6–20 characters and match the password regex: at least one lowercase letter, uppercase letter, digit, and non-alphanumeric non-whitespace character; no whitespace anywhere |
| display_name | string | Yes | After trimming ordinary spaces, 1–50 Unicode code points; Chinese, mixed case, symbols, spaces and emoji allowed; reject all-space values and NUL |
| username | string | Yes | Trim ordinary spaces and lowercase ASCII letters; 3–30 characters from a-z, 0-9, period, underscore and hyphen; repeated and edge symbols allowed; unique |
| verification_code | string | Yes | Six ASCII digits received by email; preserve leading zeroes and send exactly as received |

Trimming here means removing leading/trailing ASCII spaces, not all Unicode whitespace. Passwords are also currently trimmed; this should be corrected later. For now, do not use passwords with leading/trailing spaces. Non-ASCII password length and character classification must not be interpreted as Unicode character counts; the implementation does not define a complete Unicode password policy.

Current email regex:

```text
^[a-zA-Z0-9_+&*-]+(?:\.[a-zA-Z0-9_+&*-]+)*@(?:[a-zA-Z0-9-]+\.)+[a-zA-Z]{2,10}$
```

Current password regex:

```text
^(?=.*[a-z])(?=.*[A-Z])(?=.*\d)(?=.*[^A-Za-z0-9\s])\S{6,20}$
```

### Success: 201 Created

```json
{
  "id": "33e76cf5-fc26-4fff-9f88-d08690ffb863",
  "display_name": "Alice",
  "username": "alice_chat01"
}
```

`id` is a UUID string. Registration creates the user and password credential in one transaction. Successful registration does not return tokens or automatically log the user in.

### Business Errors

| HTTP status | code | Condition |
| --- | --- | --- |
| 400 | `missing_register_email` | email is missing, not a string, or originally an empty string |
| 400 | `missing_register_password` | password is missing, not a string, or originally an empty string |
| 400 | `missing_register_display_name` | display_name is missing, not a string, or originally an empty string |
| 400 | `missing_register_username` | username is missing, not a string, or empty |
| 400 | `invalid_user_name` | Invalid username format or a recognized username CHECK violation |
| 409 | `username_already_exists` | A recognized username uniqueness violation |
| 400 | `invalid_email` | Normalized email fails validation |
| 400 | `invalid_password` | Normalized password fails validation |
| 400 | `invalid_display_name` | Normalized display name fails validation |
| 409 | `email_already_exists` | Email uniqueness violation recognized by the service |
| 500 | `register_failed` | Registration service reports failure |
| 400 | missing_verification_code | Missing field, wrong type or empty string |
| 400 | verification_code_mismatch | No eligible record matched, malformed non-empty code or record already consumed |
| 400 | verification_code_expired | No unconsumed, unexpired registration code remains, or the selected record expired before creation |
| 429 | verification_code_attempts_exceeded | Unexpired unconsumed records exist, but all have exhausted their attempts; request a new code |

When multiple fields are invalid, only the first detected error is returned. Duplicate-email mapping depends on database error code `23505` and constraint name `password_credentials_login_email_unique`; the database schema must match the code.

### 4.3 Matching, attempts and transaction behavior

Registration accepts a match against any registration code record for the normalized email that is unconsumed, unexpired and still has attempts remaining. Requesting a new code does not immediately invalidate an older eligible code.

The client submits the plaintext code string. The server computes HMAC-SHA256 using EMAIL_CODE_HMAC_KEY, the register purpose, normalized email and code, then checks the stored digest. The frontend never computes or sends this digest.

attempt_count counts attempts already used; remaining attempts are max_attempts minus attempt_count. A non-empty incorrect or malformed code increments attempt_count for every eligible record of that email by one. This decrement of remaining attempts commits even when registration is rejected. The final permitted wrong attempt returns verification_code_mismatch; a subsequent attempt returns verification_code_attempts_exceeded if no usable record remains. Missing, wrong-type or empty fields fail Handler validation before this counter is changed. Other registration fields are validated before code verification.

A match does not consume the code immediately. The repository returns the matched record ID, then registration rechecks and locks it, marks consumed_at, creates the user and password credential, and sets email_verified_at in one transaction. Unique-constraint or other insertion failures roll all those writes back, preserving an otherwise usable code. Concurrent reuse cannot create two accounts from the same record.

After HTTP 201, use the existing login and device-completion flow. The response does not contain access or refresh tokens. Store the user data and transition to login. For wrong codes allow correction; for expiry or exhausted attempts request a new code, observing the resend cooldown. Keep the email unchanged between requesting and registering, or request a code for the new email.

### 4.4 Backend deployment prerequisites

The database must contain app.email_verification_codes with code_digest, attempt_count, max_attempts, expires_at and consumed_at; the runtime role needs SELECT, INSERT and UPDATE. The default schema uses attempt_count = 0 and max_attempts = 5. Password credentials need email_verified_at. Configure EMAIL_CODE_HMAC_KEY as a stable 64-hex-character encoding of 32 random bytes, alongside SMTP_URL, SMTP_USERNAME, SMTP_PASSWORD, SMTP_FROM and SMTP_FROM_NAME. Sending and registration use the same key.

Current SMTP submission is synchronous and can take up to the configured 30-second transfer timeout, plus database time. Client/proxy timeouts should account for this. After an uncertain network failure, avoid immediate duplicate requests; the existing one-minute cooldown may apply. End-to-end registration and email delivery still require deployment-environment validation.

### 4.5 Check registration availability

GET /check_registration_availability is public. The current implementation reads a JSON request body. Set Content-Type: application/json.

Email query:

~~~json
{"email":"alice@example.com"}
~~~

Username query:

~~~json
{"username":"alice_chat01"}
~~~

Send one field per query. A non-empty string email takes precedence; otherwise the handler tries username. If neither is a non-empty string, it returns missing_register_information. The chosen value is trimmed of edge ASCII spaces and lowercased. A whitespace-only value is rejected.

Success always uses HTTP 200, Content-Type: application/json and Cache-Control: no-store.

~~~json
{"available":true}
~~~

available=true means the identifier is currently unoccupied; false means already registered. The response key is spelled available. Emails are checked in password credentials and usernames in users. Inactive accounts retain their identifiers. This endpoint checks occupancy; registration performs full format validation.

| HTTP | code | Meaning |
|---|---|---|
| 400 | missing_request_body | Missing body |
| 400 | invalid_json | Invalid JSON or body is not an object |
| 400 | missing_register_information | Neither email nor username is a usable string, or the chosen value is all spaces |
| 503 | database_unavailable | Database connection unavailable |
| 500 | registration_availability_failed | Database query failed |

Show an occupied indication for available=false. A true result is only a snapshot; concurrent registration can still produce 409 at registration time. Associate asynchronous replies with their queried value so an old reply cannot overwrite newer input.

The current transport is GET with a JSON body. Verify that the client and proxy forward it. URL query parameters alone are not read by this handler.

Windows PowerShell example:

~~~powershell
$bodyFile = Join-Path $env:TEMP ("availability-" + [guid]::NewGuid().ToString("N") + ".json")
try {
    [System.IO.File]::WriteAllText($bodyFile, '{"username":"alice_chat01"}')
    curl.exe -i --request GET "https://aittelegramapi.uk/check_registration_availability" --header "Content-Type: application/json" --data-binary "@$bodyFile"
}
finally {
    Remove-Item -LiteralPath $bodyFile -ErrorAction SilentlyContinue
}
~~~
### 4.6 Password recovery

Use public HTTPS POST requests with `Content-Type: application/json`. No Access Token is required. Each example shows the request followed by its HTTP 200 response.

#### Step 1 — POST /get_reset_email_code

```json
{"email":"alice@example.com"}
```

```json
{"success":true,"code":"verification_code_requested","expires_in":300,"resend_after":60}
```

Display “If this email is registered, check your inbox.” Enable resend after 60 seconds. Unknown addresses and requests during cooldown get the same response without a new email. Codes expire 300 seconds after creation. A repeat request does not extend an existing code. Skip registration availability checks. Registration codes cannot reset passwords.

#### Step 2 — POST /verify_reset_email_code

```json
{"email":"alice@example.com","verification_code":"012345"}
```

```json
{"success":true,"verification_id":"e81eb092-b63b-4f02-9afc-4852633b3425"}
```

Reuse the email from step 1. The server trims surrounding spaces and lowercases it. Keep the six digits as a string, including leading zeros. Invalid nonempty strings count as attempts against all eligible codes, including earlier codes still valid after a resend.

Clear the code on success. Keep the returned `verification_id` only in memory. It authorizes a password change. Keep it out of logs, analytics and URLs. Each record can be verified once. If the response is lost, the app restarts or the email changes, discard the recovery state and request another code after cooldown.

#### Step 3 — POST /reset_passwords

```json
{"verification_id":"e81eb092-b63b-4f02-9afc-4852633b3425","new_password":"Example!839a"}
```

```json
{"success":true}
```

Use the UUID from step 2 within 10 minutes of verification. No email or code is required. Confirm both password inputs match locally and send the password unchanged. Require 6–20 UTF-8 bytes with ASCII uppercase, lowercase, a digit and a special character such as `!`. Reject whitespace, NUL and the current password.

Disable duplicate submissions. HTTP 200 confirms that the password reset transaction committed. The response remains `{"success":true}` with no credentials or device list. Clear the password and verification ID and return to section 5 to sign in. If the response is lost, try the new password before restarting recovery.

#### Signing out devices after a password reset

One transaction consumes the verification record, updates the password and change time, invalidates outstanding valid Login Tickets and revokes all valid Refresh Tokens across the account’s devices. Earlier verification codes can no longer reset the password. Device registrations and keys are retained.

After commit the server queues the following WebSocket text frame for online devices it can locate, followed by Close code `4002` with reason `password_changed`. HTTP success does not confirm delivery. A failed notification cannot roll back the reset or turn a committed reset into an HTTP failure.

```json
{"type":"auth.session_revoked","payload":{"reason":"password_changed"}}
```

1. Either the event or Close code `4002` triggers sign-out. Do not wait for both or send an application ACK. On HTTP 200 the initiating client should do the same if still signed into the affected account’s old session. HTTP and WebSocket events may arrive in either order.
2. Invalidate only the affected old session. Stop reconnects, refresh and call recovery, end local calls and release the connection. Ignore duplicates, stale callbacks and late refresh results so a new login is unaffected.
3. Clear that session’s Access Token, Refresh Token, Login Ticket and cached authorization headers. Keep local history, device ID and private keys. Show “Password changed. Please sign in again.” Do not revoke the device.
4. Offline devices or clients that miss both frames may still use an issued Access Token until expiry. On `401 invalid_login_ticket` during device verification or registration, discard the ticket and repeat password login. On `401 invalid_refreshToken` during refresh, clear the session and show login without retrying. Network failures and 5xx responses alone do not indicate a password change.

#### Errors

Branch on HTTP status and `error.code`.

| Step | HTTP | error.code | Client action |
| --- | --- | --- | --- |
| All | 400 | `invalid_json` | Check JSON. Empty bodies in steps 1 and 2 return `missing_request_body` |
| 1, 2 | 400 | `missing_email`, `invalid_email` | Check email format and 254-byte limit |
| 1 | 503 | `verification_email_send_failed` | Retry after cooldown |
| 2 | 400 | `missing_verification_code`, `verification_code_mismatch` | Allow manual correction |
| 2 | 400 / 429 | `verification_code_expired` / `verification_code_attempts_exceeded` | Request another code after cooldown |
| 3 | 400 | `invalid_verification_id`, `invalid_or_expired_verification` | Check UUID and restart recovery if invalid or used |
| 3 | 400 | `missing_new_password`, `invalid_password`, `same_password` | Correct the password and reuse the ID while valid |
| All | 503 | `database_unavailable` | Service temporarily unavailable |
| 1, 2 / 3 | 500 | `verification_code_failed` / `password_reset_failed` | Display failure and avoid automatic retries |

In addition to section 4.4, require nullable `app.email_verification_codes.verified_at` (timestamptz), support for purpose `reset_password` and permission to update `app.password_credentials.password_hash` and `password_changed_at`.

The database role also needs read and update access for `app.login_tickets.consumed_at` and `app.refresh_tokens.revoked_at`, plus read access to `app.user_devices`.

## 5. Password login: obtain a one-use login_ticket

### POST `/login_by_email`

Public endpoint; no Authorization needed. Supply email/password only. Legacy device_id is ignored here. Account registration does not issue a ticket: call password login afterward.

```json
{"email":"amy_chat01@example.com","password":"TestPass123@"}
```

| Field | Rule |
|---|---|
| email | Nonempty string; existing trim/lowercase normalization remains |
| password | Nonempty string; existing conversionInput normalization remains |

Success200:

```json
{"code":"login_success","login_ticket":"0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef","expires_in":300,"id":"0776df58-9cbe-4f81-b613-4439f6c3b566","email":"alice@example.com","display_name":"Alice","username":"alice_chat01"}
```

The example ticket illustrates64 lowercase hex characters, not a usable credential. Use the actual response value. expires_in is seconds from database issuance, not from client receipt. Success also returns database-confirmed `id`, `email`, `display_name` and `username` after password and account checks. The email comes from stored password credentials and the names come from the user record. Existing ticket fields remain. Final tokens and device_status are returned on device login completion. Auth behavior and device verification responses are unchanged.

| HTTP | code | Condition |
|---|---|---|
| 400 | missing_request_body | Empty body |
| 400 | invalid_json | Invalid JSON/non-object |
| 400 | missing_register_email | Missing/non-string/empty email; legacy spelling retained |
| 400 | missing_register_password | Missing/non-string/empty password |
| 401 | invalid_credentials | Unknown account or wrong password |
| 403 | account_disabled | Account invalid, including recheck before issuance |
| 503 | service_unavailable | Database connection failure |
| 500 | internal_error | Other SQL/constraint/conversion/processing failure |

These Handler errors contain only code, e.g. {"code":"internal_error"}, not error.code. Such500 means the login Handler ran, not a wrong route or necessarily a bad password. Missing ticket table/privileges are diagnosed in Section22. The TooManyRequests enum is not an implemented rate limiter.

Existing devices next POST /device_verification; new devices POST /register_device. Both require login_ticket. A ticket cannot authenticate protected APIs, refresh tokens or a WebSocket upgrade. See Section21.

## 6. Verify an Access Token

### POST `/verify_access_token`

```http
POST /verify_access_token HTTP/1.1
Host: aittelegramapi.uk
authorization: Bearer ACCESS_TOKEN
Content-Length: 0
```

No JSON body is required. Do not submit a Refresh Token here.

### Success: 200 OK

**The current response body is empty**, although main sets `Content-Type: application/json`. The Handler constructs `{"success":"success"}` but never assigns it to `response.body`. Clients therefore cannot currently parse the successful response as JSON.

This endpoint establishes that the token passed validation and reached the protected Handler. It does not additionally check whether the user still exists or is disabled, and it does not return user details.

### Authentication Errors

| HTTP status | code | Condition |
| --- | --- | --- |
| 401 | `invalid_access_token` | Missing authentication header, incorrect Bearer format, malformed token, or verification failure |
| 401 | `access_token_expired` | Authentication service explicitly returns Expired |

The current code handles JWT library verification errors before manually checking expiration. An expired token may therefore be classified as `invalid_access_token`; clients must not assume every expiration produces `access_token_expired`. Current 401 responses do not set `WWW-Authenticate`.

### Internal Call Chain

`HttpSession → Router::route → Router::protected_route → AuthMiddleWare::authenticate → AccessTokenService::verify → protected_handler(request, userId)`.

Clients do not need to call this endpoint before accessing other protected endpoints. Each future protected endpoint should authenticate its own request through the same mechanism. This is currently the only endpoint registered as protected in main.

## 7. Obtain a New Access Token Using a Refresh Token

### GET `/refresh_token`

After a password reset, old Refresh Tokens return `401 invalid_refreshToken`. See section 4.6 for sign-out handling.

No Access Token is required, but the plaintext Refresh Token must be submitted in a JSON body:

```json
{
  "refreshToken": "REFRESH_TOKEN"
}
```

The input field is camelCase `refreshToken`, not the `refresh_token` field returned by device login completion. Do not submit the database hash instead of the token. No user_id is required.

The server hashes the submitted plaintext, locates the unique matching record, checks revocation and expiration, and obtains user_id from that record.

### Success: 200 OK

```json
{
  "id": "33e76cf5-fc26-4fff-9f88-d08690ffb863",
  "access_token": "NEW_ACCESS_TOKEN",
  "refresh_token": "REFRESH_TOKEN"
}
```

- The returned Refresh Token is the same token submitted in the request. **It is not rotated, and its database expiration is not extended.**
- The new Access Token is valid for 15 minutes from generation.
- The successful response currently does not explicitly set `Content-Type: application/json`, despite containing JSON text.
- Refresh currently validates the token record only, without checking the user's is_active status.

### Business Errors

| HTTP status | code | message / condition |
| --- | --- | --- |
| 400 | `missing_refreshToken` | Missing refresh token; field missing, not a string, or empty |
| 401 | `invalid_refreshToken` | Invalid refresh token; no matching hash record |
| 401 | `invalid_refreshToken` | Refresh token is expired; token expired or revoked |

Expired or revoked Refresh Tokens cannot refresh access; the user must log in again. When an expired, not-yet-revoked record is found, the current service first asks the Repository to mark it revoked. If that database write fails, an infrastructure error may be returned instead of 401.

A GET request body is unsuitable for normal browser frontend usage. When migrating this endpoint to POST, update main's route registration, clients, and this document together. Do not use POST before changing the code, and do not move the token into a URL query parameter to work around the GET-body limitation.

Refresh lookup joins user_devices/users and requires the credential's owned active device and active account. Failure appears as401 invalid_refreshToken. Clients submit the original token, never its hash or a login_ticket. Refresh neither rotates nor extends expiry. The response omits device_id; retain the ID saved during device login completion.

## 8. Legacy User Lookup

### GET `/user`

```http
GET /user HTTP/1.1
Host: aittelegramapi.uk
X-User-Email: alice@example.com
```

This is a public debugging endpoint with no Access Token verification.

| HTTP status | code / response | Condition |
| --- | --- | --- |
| 400 | `missing_user_email` | X-User-Email missing or empty |
| 404 | `user_not_found` | Query completes but no user is found |
| 200 | JSON containing id and display_name | Query and serialization succeed |
| 500 | `internal_server_error` | SQL/schema mismatch or another internal error |

The Repository still executes `SELECT id, username, email FROM users WHERE email = $1`, which does not match the new `app.users` / `app.password_credentials` schema. Actual behavior also depends on database search_path and whether legacy tables still exist.

The UUID object is also assigned directly to JSON instead of explicitly converted to a string as in registration/device login completion. Do not rely on a consistent string format for this endpoint's id field. This endpoint is not ready to serve as a formal user-profile API, so no stable successful-response contract is provided here.

## 9. Windows PowerShell: complete an existing-device login

These are PowerShell commands, not CMD. baseUrl must be a plain URL string, not Markdown link syntax. Replace account and its active device ID. For a first device, use registration in Section13 instead of verification.

```powershell
$ErrorActionPreference = 'Stop'
$baseUrl = 'http://localhost:8081'

# Existing active device of this account; replace before executing.
$deviceId = 'f7ab7d41-9955-4a73-922d-7b7a80ebdac4'
$password = [System.Net.NetworkCredential]::new('', (Read-Host 'Password' -AsSecureString)).Password

$loginBody = @{ email = 'alice_chat01@example.com'; password = $password } | ConvertTo-Json -Compress
$loginArgs = @{
    Method = 'Post'; Uri = "$baseUrl/login_by_email"
    ContentType = 'application/json; charset=utf-8'
    Body = [System.Text.Encoding]::UTF8.GetBytes($loginBody)
    TimeoutSec = 20; ErrorAction = 'Stop'
}
$login = Invoke-RestMethod @loginArgs
if ($login.code -ne 'login_success' -or -not $login.login_ticket) { throw 'Password login did not issue a ticket' }

$verifyBody = @{ login_ticket = $login.login_ticket; device_id = $deviceId } | ConvertTo-Json -Compress
$verifyArgs = @{
    Method = 'Post'; Uri = "$baseUrl/device_verification"
    ContentType = 'application/json; charset=utf-8'
    Body = [System.Text.Encoding]::UTF8.GetBytes($verifyBody)
    TimeoutSec = 20; ErrorAction = 'Stop'
}
$verified = Invoke-RestMethod @verifyArgs
if (-not $verified.access_token -or -not $verified.refresh_token) { throw 'Device login did not issue tokens' }
$accessToken = $verified.access_token
$refreshToken = $verified.refresh_token
$userId = $verified.id
$deviceId = $verified.device_id
Write-Host "Login complete: user=$userId device=$deviceId"
# Do not log the credential objects in normal client code.
```

New device: execute the password-login portion, then POST /register_device with that ticket and Section13's public material. Save id/device_id/access_token/refresh_token from completion. Password login alone creates no refresh credential.

## 10. Current Limitations and Follow-Up Work

The following items are future work, not already implemented capabilities:

1. Fix case-insensitive header handling so valid authentication and Content-Length headers are not missed.
2. Write an explicit successful JSON body for `/verify_access_token` and add Content-Type to successful refresh responses.
3. Change refresh to POST and standardize refresh_token field names and error codes.
4. Distinguish JWT expiration from other verification failures and test expiration paths.
5. Stop modifying submitted passwords through trimming; plan compatibility for existing accounts before changing this behavior.
6. Define how disabling a user affects existing tokens. Login and refresh lookup now check active account; refresh also checks the owned active device. Standalone JWT verification does not query account/device status; business endpoints perform their own checks.
7. Fix or remove the legacy `/user` endpoint. A formal user endpoint should address authorization and consistent UUID serialization.
8. Refresh Token rotation, logout, logout from all devices, third-party login, email verification, automatic token cleanup, rate limiting, and CORS preflight are not documented as available APIs: main does not expose their corresponding endpoints or complete workflows. A Repository function alone does not mean the HTTP feature is connected.

Examples now use the domain provided by the user, but configuring a domain and HTTPS does not establish production readiness. The limitations above still need attention. Public deployment requires separate verification of TLS certificates, network exposure, request limits, and authentication security. No registration, login, or other test requests were sent to the public service during this documentation update.

## 11. Source References for Maintenance

| Area | Source |
| --- | --- |
| Port and public/protected route registration | [main.cpp](../src/main.cpp) |
| Route matching and authentication error responses | [Router.cpp](../src/handler/Router.cpp) |
| Registration, login, legacy lookup, verification success response | [UserHandler.cpp](../src/handler/UserHandler.cpp) |
| Refresh request and response handling | [RefreshTokenHandler.cpp](../src/handler/RefreshTokenHandler.cpp) |
| Reading the Bearer header | [AuthMiddleWare.cpp](../src/http/AuthMiddleWare.cpp) |
| Access Token generation and verification | [AccessTokenService.cpp](../src/Auth/AccessTokenService.cpp) |
| Refresh Token generation, hashing, and validation | [RefreshTokenService.cpp](../src/Auth/RefreshTokenService.cpp) |
| Registration validation rules | [RegisterService.cpp](../src/service/RegisterService.cpp) |
| Login workflow | [LoginService.cpp](../src/service/LoginService.cpp) |
| User, friendship and device-revocation SQL | [UserRepository.cpp](../src/repository/UserRepository.cpp) |
| Ticket generation and final token issuance | [LoginTicketService.cpp](../src/service/LoginTicketService.cpp) |
| Ticket storage/consumption transaction | [LoginTicketRepository.cpp](../src/repository/LoginTicketRepository.cpp) |
| Refresh insert/query/lifetime | [RefreshTokenRepository.cpp](../src/repository/RefreshTokenRepository.cpp) |
| Completion response/error mapping | [LoginTicketResponse.h](../include/handler/LoginTicketResponse.h) |
| HTTP request parsing | [HttpParse.cpp](../src/http/HttpParse.cpp) |
| Common exception-to-HTTP-error mapping | [HttpSession.cpp](../src/http/HttpSession.cpp) |

Whenever endpoint paths, parameters, statuses, or response structures change, update both language versions in the same change and rerun the registration → login → protected access → refresh test sequence.

## 12. User Discovery and Friendship Endpoints

All endpoints in this section require the lowercase header `authorization: Bearer ACCESS_TOKEN`.
Authentication failures return 401 with `invalid_access_token` or `access_token_expired`,
depending on the middleware classification. The acting user ID comes from the token, not the body.
UUIDs are JSON strings. This update was checked against source code; no live API tests were run.

### 12.1 GET `/find_user_by_username`

Currently requires a JSON body, not query parameters:

```json
{"username":"bob_chat01"}
```

Success: 200.

```json
{"id":"0776df58-9cbe-4f81-b613-4439f6c3b566","username":"bob_chat01","display_name":"Bob"}
```

Lookup uses an exact username match without automatic lowercasing. Errors:

| HTTP | code | Condition |
| --- | --- | --- |
| 400 | missing_request_body / invalid_json | Empty body or invalid JSON object |
| 400 | missing_username | Missing, non-string, or empty username |
| 400 | cannot_find_myself | Searching for the authenticated user |
| 404 | user_not_found | No matching user |

Database exceptions use the common HTTP-layer mapping. GET bodies have limited interoperability;
this describes the implementation, not the recommended long-term API design.

### 12.1.1 GET `/find_user_by_email`

Requires `Authorization: Bearer <access_token>`, just like username lookup. Supply `Content-Type: application/json` and a JSON body (not query parameters):

```json
{"email":"bob@example.com"}
```

Success (200) returns the same public fields as username lookup:

```json
{"id":"0776df58-9cbe-4f81-b613-4439f6c3b566","username":"bob_chat01","display_name":"Bob"}
```

Email lookup trims surrounding spaces and compares case-insensitively. The response does not include email. Errors: 400 missing_request_body / invalid_json for an empty body or invalid JSON object; 400 missing_email for a missing, non-string or empty email; 400 cannot_find_myself for self lookup; 404 user_not_found for no match. Invalid or missing access tokens use the common authentication response. Database exceptions use the common HTTP-layer mapping. GET body interoperability limitations are the same as for username lookup.

### 12.2 POST `/request_friendship`

```json
{"friend_id":"0776df58-9cbe-4f81-b613-4439f6c3b566","message":"Hi Bob, I am Alice!"}
```

friend_id is the target user's UUID. message is optional; currently non-string or empty values also
become an empty string. Success is **200 with an empty body**: the request has been saved,
not necessarily delivered or accepted.

| HTTP | code | Condition |
| --- | --- | --- |
| 400 | missing_request_body / invalid_json | Invalid body |
| 400 | missing_friend_id | Missing, non-string, or empty friend_id |
| 400 | cannot_request_friendship_myself | Self-request |
| 409 | request_already_exists | A pending request exists between the pair and its unique-index error is recognized |
| 503 | request_friendship_failed | Service exceptions caught by the current Handler |

Invalid UUID conversion currently occurs outside the try block and may return a generic 500.
A nonexistent target may trigger a foreign-key error mapped to 503, not 404.
The request message is server-readable text, not end-to-end encrypted chat content.

After storing the request, the Handler attempts push_To_User for the recipient's online devices. Notification construction/queueing exceptions are logged without changing the successful200 empty response into503. Offline or missed notifications are recovered through /fetch_unprocessed_friend_request. Notification is not acceptance and does not use encrypted-envelope ACKs.

The event type is friend.request.received with a single-item unprocessed_requests array matching pending-list fields: request_id and id are UUID strings, id identifies the requester, and message contains the request note. Pool queues a copy to each indexed online device of the recipient, including devices on other Workers. Deduplicate/update by request_id across push and fetch. Fetch pending requests after reconnect or missed delivery. The event is an incremental item, not a full-list replacement, and does not use chat.envelopes.ack.

```json
{
  "type": "friend.request.received",
  "unprocessed_requests": [
    {
      "request_id": "efbd99da-b38f-4ee9-9c70-6a2ef96c2820",
      "id": "85467846-84e3-4bcb-b3f9-a4f5dd1cd492",
      "display_name": "Alice",
      "username": "alice_chat01",
      "message": "Hi Bob, I am Alice!"
    }
  ]
}
```


Repository request_time now represents the database created_at as system_clock::time_point using Unix epoch microseconds for both insertion results and list reads. Neither the HTTP list nor current push exposes request_time; no new wire timestamp field is introduced.


### 12.3 GET `/fetch_unprocessed_friend_request`

No body. Returns pending requests addressed to the authenticated user, ordered by creation time
and request ID descending.

```json
{
  "unprocessed_requests": [
    {
      "request_id": "efbd99da-b38f-4ee9-9c70-6a2ef96c2820",
      "id": "85467846-84e3-4bcb-b3f9-a4f5dd1cd492",
      "username": "alice_chat01",
      "display_name": "Alice",
      "message": "Hi Bob, I am Alice!"
    }
  ]
}
```

request_id identifies the request; id identifies its sender. Use request_id when processing it.
Currently, no requests returns `{"unprocessed_requests":"None"}`, not an empty array.
Success is 200; caught exceptions return 503 `fetch_new_request_failed`.
Processed requests are excluded. The response currently omits the request timestamp.

### 12.4 POST `/process_friendship_request`

```json
{"request_id":"efbd99da-b38f-4ee9-9c70-6a2ef96c2820","process":"accepted"}
```

| process | Authorized actor | Effect |
| --- | --- | --- |
| accepted | Recipient | Accept and create both friendship directions in one transaction |
| rejected | Recipient | Reject without creating a friendship |
| cancelled | Requester | Cancel without creating a friendship |

Do not submit requester_id or friend_id; both identities are read from the stored request.
Success: 200.

```json
{"request_id":"efbd99da-b38f-4ee9-9c70-6a2ef96c2820","status":"accepted","already_processed":false}
```

Repeating the same action returns 200 with already_processed=true, without duplicate relationships
or restoring a friendship deleted later. A row lock serializes operations on the same request.
Database failures within acceptance roll back the transaction. A connection loss can leave the
commit outcome uncertain; retry using the same request_id and process.

| HTTP | code | Condition |
| --- | --- | --- |
| 400 | missing_request_body / invalid_json | Invalid body |
| 400 | invalid_request_id | Missing, non-string, empty, or invalid UUID |
| 400 | invalid_process | Missing, wrong type, or not one of the three allowed values |
| 403 | friend_request_forbidden | Actor is not authorized for this action |
| 404 | friend_request_not_found | Request does not exist |
| 409 | friend_request_already_processed | Request already has a different final state |
| 503 | database_unavailable | Database connection error |
| 500 | process_friend_request_failed | Other database errors |

Real-time notifications, blocking, and disabled-account checks are not integrated.
Results remain in the database; no notification-list endpoint was added in this change.

### 12.5 GET `/fetch_friends`

No body or query parameters. Fetches only the authenticated user's friends; supplying another
user_id in a body does not change the query identity. Joins app.friend_relation to app.users
and returns public fields ordered by username and user ID.

Success: 200.

```json
{
  "friends": [
    {
      "id": "0776df58-9cbe-4f81-b613-4439f6c3b566",
      "username": "bob_chat01",
      "display_name": "Bob",
      "avatar_id": "a7c2d8e1-4f56-47b9-8a31-2d6e390bc123"
    }
  ]
}
```

No friends returns `{"friends":[]}`, not 404 or the string "None".
Each friend includes `avatar_id`. It is a UUID string when the friend has an active account and a current, active, unrevoked avatar. Otherwise the value is JSON `null`, and the friend remains in the list. Clients can show a placeholder and [download the avatar](#24-download-an-avatar) on demand when a UUID is present.
Currently returns all friends without pagination or filtering existing relationships by is_active.
Emails, password hashes, and tokens are excluded.
The friendship table must contain established relationships only, not legacy pending records.

| HTTP | code | Condition |
| --- | --- | --- |
| 401 | invalid_access_token / access_token_expired | Authentication failure |
| 503 | database_unavailable | Database connection error |
| 500 | fetch_friends_failed | Other database errors |

Other uncaught exceptions are mapped by the HTTP layer to 500 `internal_server_error`.

### 12.6 Windows PowerShell Integration Example

These are not CMD commands. Do not put spaces after continuation backticks.
Use disposable test accounts and never publish real tokens.

```powershell
# Log in as Bob
$loginBody = @{
    email = "bob_chat01@example.com"
    password = "TestPass123@"
} | ConvertTo-Json -Compress

$login = Invoke-RestMethod -Method Post `
    -Uri "http://localhost:8081/login_by_email" `
    -ContentType "application/json" -Body $loginBody

$verified = Invoke-RestMethod -Method Post -Uri 'http://localhost:8081/device_verification' -ContentType 'application/json' -Body (@{
    login_ticket = $login.login_ticket
    device_id = '6b73d84c-f23f-4932-8b4c-d320913914e3'
} | ConvertTo-Json -Compress)
$bobToken = $verified.access_token

# Fetch pending requests and copy the desired request_id
Invoke-RestMethod -Method Get `
    -Uri "http://localhost:8081/fetch_unprocessed_friend_request" `
    -Headers @{ authorization = "Bearer $bobToken" } |
    ConvertTo-Json -Depth 10

# Accept a chosen request after user confirmation; replace the UUID placeholder
$processBody = @{
    request_id = "REPLACE_WITH_REQUEST_UUID"
    process = "accepted"
} | ConvertTo-Json -Compress

# Fetch friends
Invoke-RestMethod -Method Get `
    -Uri "http://localhost:8081/fetch_friends" `
    -Headers @{ authorization = "Bearer $bobToken" } |
    ConvertTo-Json -Depth 10
```

Acceptance checks: an empty array for no friends; mutual visibility after acceptance; no new friendship
after rejection/cancellation; 401 without a token; no reading other users' lists through body fields;
and no duplicate relationships after repeated acceptance.


## 13. Register a device using a login ticket

### POST `/register_device`

Supply login_ticket in the body. A normal Bearer token alone no longer authorizes registration. User identity comes from the ticket; a body user_id is ignored.

```json
{
  "login_ticket": "64_LOWERCASE_HEX_CHARACTERS",
  "device_name": "Alice phone",
  "protocol_suite": "TEST-X25519-XEdDSA-HKDF-SHA256-v1",
  "identity_public_key_hex": "64_HEX_CHARACTERS",
  "signed_prekey_id": "42",
  "signed_prekey_public_hex": "64_HEX_CHARACTERS",
  "signed_prekey_signature_hex": "128_HEX_CHARACTERS"
}
```

Key/signature examples are placeholders. Existing validation remains:32-byte hex public keys,64-byte hex signature, non-negative BIGINT decimal string signed_prekey_id, nonblank device name and suite. Encoding validation is not cryptographic signature validation.

One transaction locks/consumes the ticket, creates an active device and initial bundle, and inserts a device-bound Refresh Token. Any failure rolls back all writes. Success201:

```json
{
  "id": "85467846-84e3-4bcb-b3f9-a4f5dd1cd492",
  "device_id": "f7ab7d41-9955-4a73-922d-7b7a80ebdac4",
  "device_status": "active",
  "access_token": "ACCESS_TOKEN",
  "refresh_token": "REFRESH_TOKEN"
}
```

| Request field | Type/rule |
|---|---|
| login_ticket | Nonempty string; completion requires64 lowercase hex characters and an existing unused/unexpired record |
| device_name | Nonempty, nonblank string |
| protocol_suite | Nonempty, nonblank string; no suite allowlist yet |
| identity_public_key_hex | 64 hex characters encoding32 bytes, no prefix |
| signed_prekey_id | Decimal string in0..9223372036854775807; JSON numbers rejected |
| signed_prekey_public_hex | 64 hex characters encoding32 bytes |
| signed_prekey_signature_hex | 128 hex characters encoding64 bytes |

Original400 field errors use invalid_FIELD, e.g. invalid_signed_prekey_id. Missing/wrong-type/empty ticket returns401 invalid_login_ticket. With a supplied ticket, malformed key fields may produce400 before database ticket validation. Registration maps nonconnection DB errors, including transaction conflicts, to500 register_device_failed; it does not share verification's503 retry_later mapping.

The response now includes final tokens, not only device_id. Save the new device ID and tokens, then upload one-time prekeys and connect WebSocket. One ticket completes either registration or verification once; replay returns401 invalid_login_ticket without creating another device. Registration with another newly issued ticket may still create a new device; handle response loss explicitly. Errors and deployment requirements are in Section21.

### 14. Upload one-time prekeys

Protected `POST /upload_one_time_prekeys`, with `authorization: Bearer <access_token>`.
The device must belong to the authenticated user and be active. Private keys stay on the client.

```json
{"device_id":"c3939b6f-ee63-4448-b6ae-949a8bf47d49","prekeys":[{"prekey_id":1001,"public_key_hex":"06625dca527fc9b0fcad1acf661c5fed1e1cf85f25f403fa629b3e24b125d24a"}]}
```

Upload 1–10 entries. Each ID is a JSON integer in 0–2147483647 (the existing Repository uses C++ int); each public key is 64 hex characters encoding 32 bytes. Generate actual one-time public keys on the client; the example only demonstrates the format.
IDs must be unique within the batch and must not already exist for this device. The Repository inserts the batch in one transaction; any failure rolls back the entire batch.

Success: `201`, `{"device_id":"c3939b6f-ee63-4448-b6ae-949a8bf47d49","uploaded_count":1}`.
Errors use the existing error/code/message envelope: 400 for invalid input or duplicate IDs within the batch; 401 for authentication failure; 403 `device_unavailable`; 409 `prekey_already_exists`; 503 `database_unavailable`; 500 `upload_prekeys_failed`.
Validation checks encoding and device ownership, not possession of the private key. Insertion rechecks active device ownership and account status under FOR SHARE locks in the same transaction, serialized with device revocation.


## 15. Claim your own or a friend's device one-time prekey

Protected `POST /get_one_time_prekey`, with `authorization: Bearer <access_token>`.
Request: `{"friend_id":"FRIEND_UUID","device_id":"FRIEND_DEVICE_UUID"}`.
Both fields must be canonical UUID strings. The caller is supplied by authentication, never by the request body.
For a different target account, the Service verifies friendship; for your own account it skips only the friendship requirement. It verifies active target device ownership before claiming. The Repository rechecks authorization in one transaction, locks the friendship, device and both account rows with FOR SHARE, and requires both accounts to be active. It then claims one available prekey using FOR UPDATE SKIP LOCKED and UPDATE RETURNING. A response is sent only after commit; denied requests consume no keys.
200: `{"friend_id":"FRIEND_UUID","device_id":"FRIEND_DEVICE_UUID","prekey_id":1001,"public_key_hex":"64_HEX_CHARACTERS"}`.
400: missing_request_body, invalid_json, invalid_friend_id or invalid_device_id. 401: existing token errors. 403: not_friends or device_unavailable. 404: prekey_unavailable (including temporarily locked remaining records). 503: database_unavailable. 500: claim_prekey_failed.
This returns only a one-time prekey, not a complete session bundle. Retry is not idempotent and may consume a different key; claimed keys must not be returned to inventory after response loss. Claim rate limiting is not yet implemented.


## 16. List active devices of yourself or a friend

Protected `POST /user_devices`, header `authorization: Bearer <access_token>`.
Send `{}` for your own devices, or `{"target_user_id":"TARGET_USER_UUID"}` for yourself/a friend.
The caller always comes from the token. The legacy `friend_id` field is accepted; if both fields are present they must identify the same UUID.
The old `POST /friend_devices` route remains an alias, but still requires an explicit target field.

For your own account no friendship row is required. Other accounts must be friends. The query rechecks authorization and requires active accounts and active target devices; pending/revoked devices are excluded.
Results are ordered by created_at and device_id, without pagination. An empty result is `devices: []`.
The current device may be included: clients must exclude their current device ID when establishing peer sessions.

Example own-account response (UUID/hex values are placeholders):
```json
{
  "target_user_id": "MY_USER_UUID",
  "friend_id": "MY_USER_UUID",
  "is_own_device": true,
  "devices": [{
    "device_id": "MY_OTHER_DEVICE_UUID",
    "user_id": "MY_USER_UUID",
    "is_own_device": true,
    "device_name": "My iPad",
    "status": "active",
    "identity_public_key_hex": "64_HEX_CHARACTERS",
    "protocol_suite": "TEST-X25519-XEdDSA-HKDF-SHA256-v1"
  }]
}
```
Friend responses have `is_own_device: false`. The server computes this flag; it is not an authorization input. `friend_id` is retained as a compatibility alias for the target user, even for your own account.
400: missing_request_body / invalid_json / invalid_target_user_id / conflicting_target_user_id; legacy route missing target: invalid_friend_id. 401: token errors. 403: not_friends. 503: database_unavailable. 500: fetch_user_devices_failed.
No keys are consumed by listing.

## 17. Fetch your own or a friend's device signed prekey bundle

Protected `POST /get_device_key_bundle`, header `authorization: Bearer <access_token>`.
Request: `{"friend_id":"FRIEND_UUID","device_id":"DEVICE_UUID"}`.
The Repository checks that the target is yourself or a friend, active accounts, active target device ownership, and a current unexpired bundle. Caller identity is supplied by authentication.
200: `{"friend_id":"FRIEND_UUID","device_id":"DEVICE_UUID","signed_prekey_id":42,"signed_prekey_public_hex":"64_HEX_CHARACTERS","signed_prekey_signature_hex":"128_HEX_CHARACTERS","is_current":true}`.
This matches the current DeviceKeyBundle model: signed prekey and signature only. Identity public key and protocol suite are obtained from /user_devices; key_version and timestamps are not returned. This response alone is not a complete session initialization bundle. No one-time prekey is consumed.
400: missing_request_body, invalid_json, invalid_friend_id or invalid_device_id. 401: existing authentication errors. 404: key_bundle_unavailable. 503: database_unavailable. 500: fetch_key_bundle_failed.



Both key routes accept `target_user_id` (legacy alias: `friend_id`); omitting both defaults to the authenticated user. For example, `{"device_id":"MY_OTHER_DEVICE_UUID"}` requests your own device's keys. Conflicting targets return 400 `conflicting_target_user_id`; malformed/nil targets return 400 `invalid_target_user_id`. Success responses additionally contain `target_user_id` and `is_own_device`, and retain `friend_id`. No private keys are returned.

## 18. WebSocket API (current implementation)

Implemented: envelope storage, cursor synchronization, batch receipt ACK, authenticated device-bound upgrade, and cross-Worker online push. Client push handling is detailed in18.13.

### 18.1 Endpoint, upgrade and authentication

Local example: `ws://127.0.0.1:8081/`. The current server uses port 8081. Public deployment should use a configured TLS proxy and WSS; proxy routes have not been verified here.

```http
GET / HTTP/1.1
Host: localhost:8081
Upgrade: websocket
Connection: Upgrade
Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==
Sec-WebSocket-Version: 13
Authorization: Bearer ACCESS_TOKEN
deviceID: 6b73d84c-f23f-4932-8b4c-d320913914e3
```

The sample key is a fixed test vector. Real clients should generate a fresh random 16-byte key and Base64-encode it for each connection. Key response headers:

```http
HTTP/1.1 101 Switching Protocols
Upgrade: websocket
Connection: Upgrade
Sec-WebSocket-Accept: s3pPLMBiTxaQ9kYGzzhZRbK+xOo=
```

Accept is SHA-1 of the client key concatenated with the WebSocket GUID, then Base64; this is not message encryption. The example omits other response headers.

HttpSession forwards Upgrade:websocket to the Worker without HTTP Router path validation. Before101, the Worker authenticates the HTTP Authorization header. Missing/invalid tokens receive HTTP401 with invalid_access_token; expired tokens receive access_token_expired. It sends the JSON error and closes instead of upgrading. Sec-WebSocket-Key lookup is case-insensitive and requires a non-empty value; full method, Connection, Version and key-length validation is not implemented.

Each application JSON still requires authorization or Authorization with Bearer followed by a space and a valid token. Lowercase takes precedence. Upgrade authentication does not replace message authentication. The Session binds verified user_id/device_id; supply the deviceID handshake header, not X-Device-Id. Device ownership and active state are checked before upgrade and in business transactions.

### 18.1.1 Authentication execution stages

| Stage | Current checks | Execution location |
|---|---|---|
| Before HTTP upgrade | JWT signature/claims/expiry; device ownership, active device/account | WebsocketWorker::acceptingSessions; device verification queries the database before 101 |
| Before each business JSON is queued | Object payload, token string, JWT verification, token user equals Session user, string type | Dispatcher on the current Worker call path; JWT verification itself does not query the database |
| Start of a recognized route Task | validateSessionRequest checks Session device ownership/state and request-device binding | ServiceThreadPool business thread; device verification still queries the database |
| Business transaction | Operation-specific permissions and data constraints for store/sync/ACK | Service / Repository; these checks remain in place |

Chat routes, including chat.newTextMessage_Test, check Session identity inside their Task. Sending binds sender_device_id; revocation, sync and ACK bind device_id. An A1 connection cannot operate as A2. The test route has no request-device comparison but still verifies the Session device. An unknown string type still produces no Task or reply.

This moves execution of per-message device checks; it does not reduce their database-query count or introduce Redis/device-state caching. Handshake queries still execute on the Worker. JWT verification happens before enqueueing; Task uses the captured AuthResult without repeating JWT expiry validation. There is no timer that closes a connection solely because its token expires; subsequent business messages still require a valid token.

### 18.1.2 Login and handshake testing

1. POST /login_by_email returns code=login_success, login_ticket and expires_in=300, without final tokens.
2. With a stored device_id, POST /device_verification with login_ticket and device_id. Otherwise POST /register_device with the ticket and Section 13's public-key fields.
3. Save id, device_id, access_token and refresh_token from successful completion. Upgrade with access_token, never login_ticket or refresh_token.
4. Send HTTP GET / with Upgrade headers, Authorization, deviceID, Sec-WebSocket-Key and Sec-WebSocket-Version: 13. deviceID is the HTTP header; JSON device fields keep their route-specific names.

| Test input | Expected HTTP | error.code |
|---|---|---|
| Missing/invalid access token | 401 | invalid_access_token |
| Token classified as expired | 401 | access_token_expired |
| Valid token, nonexistent device | 403 | device_not_found |
| Valid token, inactive device/account | 403 | device_not_active |
| Valid token, another user's device | 403 | device_not_owned |
| Valid token, owned active device | 101 | No JSON business body; WebSocket starts |

Rejected upgrade JSON resembles {"error":{"code":"invalid_access_token","message":"Invalid or missing access token"}}; the HTTP connection then closes. Missing deviceID, malformed UUIDs and handshake database exceptions do not currently guarantee structured responses. Expiry may also be classified as invalid_access_token by the underlying JWT verifier; clients should refresh/re-authenticate for either token error.

After rebuilding the local POSIX test project, run in Linux/WSL:

```bash
export ALICE_DEVICE_ID='YOUR_EXISTING_ACTIVE_DEVICE_UUID'
./test 127.0.0.1 8081 --handshake-only
```

An existing Alice account is required; override defaults with ALICE_EMAIL / ALICE_PASSWORD. Without ALICE_DEVICE_ID, the test registers a new fixture device and prints its UUID; with it, the test uses device_verification. This mode needs no Bob/friendship and asserts missing-token 401, invalid-token 401, unknown-device 403, then authenticated 101 and sends Close. It does not assert a Close reply. Omit the flag for the original two-minute send test, which requires Bob as a friend with an active device. Checks on 2026-10-20 used simulated networking/dependencies, not a live deployed-server acceptance run.

### 18.2 Frame and JSON rules

| Item | Current behavior |
|---|---|
| Business data | FIN=1 Text frame, UTF-8 JSON object |
| Client masking | Required; unmasked frames are protocol errors |
| Server masking | Not used |
| RSV/compression | RSV must be zero; no permessage-deflate |
| Frame payload limit | 1,048,576 bytes for the complete JSON payload |
| Length encoding | 7/16/64-bit lengths; non-minimal/invalid encodings rejected |
| Fragmentation | FIN=0 data and Continuation frames are rejected |
| TCP segmentation | Incomplete frame bytes can be buffered; this differs from message fragmentation |
| Binary | Parsed into an array, then fails current object-payload validation |
| Non-JSON Text, arrays, scalars, null | invalid_payload |

Send the application JSON directly, without the server-internal header/payload_format/payload wrapper. Missing/unknown type behavior is documented in 18.7.

### 18.3 Storage request: chat.newTextMessage

One request targets one recipient device. Replace example UUIDs with actual registered devices and a client-generated message identifier.

```json
{
  "type":"chat.newTextMessage",
  "authorization":"Bearer ACCESS_TOKEN",
  "sender_device_id":"f7ab7d41-9955-4a73-922d-7b7a80ebdac4",
  "message_id":"4ffded1c-d415-4adb-a888-703116dc192e",
  "recipient_device_id":"6b73d84c-f23f-4932-8b4c-d320913914e3",
  "protocol_version":"TEST-OPAQUE-v1",
  "packet_base64":"AQID"
}
```

| Field | Type | Required rules |
|---|---|---|
| type | string | Exactly chat.newTextMessage, case-sensitive |
| authorization | string | Bearer token; Authorization is also accepted |
| sender_device_id | string | Canonical 36-character, non-nil UUID; ownership checked in DB |
| message_id | string | Stable non-nil client retry UUID, not the database envelope UUID |
| recipient_device_id | string | Canonical non-nil UUID, different from sender device |
| protocol_version | string | Non-empty, non-blank, at most128 bytes; no suite allowlist or internal packet-version check yet |
| packet_base64 | string | Standard padded Base64, length divisible by4, no whitespace; decoded1–65536 bytes |

Encoded Base64 is limited to87,384 characters; the decoder checks full consumption and actual output size. Extra fields are ignored. No request_id, conversation_id, input seq or envelopes array is used.

AQID encodes test bytes01 02 03, not an encrypted protocol packet. The server stores opaque decoded BYTEA and cannot verify ratchet correctness or decryptability. Actual E2EE requires the client's real protocol implementation.

#### 18.3.1 Client protocol v1 · Reactions, quoted replies and edits

Send each action as a new ordinary message. Use the same outbox, device sessions, WebSocket route, offline sync and ACK logic. Construct the action before encryption and dispatch it after authenticated decryption. The server stores a new envelope and leaves the original untouched.

**1. Build the plaintext**

Suppose A sent “Meet at two tomorrow” with the target UUID below. B may react or reply. A may edit the original. Serialize exactly one object per action as UTF-8 JSON.

```json
{
  "version": 1,
  "type": "message.emoji_reaction",
  "target_message_id": "4ffded1c-d415-4adb-a888-703116dc192e",
  "content": {"emoji": "👍", "action": "add"}
}
```

```json
{
  "version": 1,
  "type": "message.reply_to_message",
  "target_message_id": "4ffded1c-d415-4adb-a888-703116dc192e",
  "content": {"text": "OK, see you tomorrow!"}
}
```

```json
{
  "version": 1,
  "type": "message.edit",
  "target_message_id": "4ffded1c-d415-4adb-a888-703116dc192e",
  "content": {"text": "Meet at three tomorrow."}
}
```

- Require integer `version` 1, a case-sensitive `type` and an object `content`. This version is independent of the encryption `protocol_version`.
- Use the original non-nil `message_id` in the same conversation for `target_message_id`. Never use a device-specific `envelope_id`, local row ID or `seq`. Repeated edits target the original. To react to a reply, target the reply's own message ID.
- Preserve one complete emoji string including modifiers and joined characters. Only `add` and `remove` are valid. To undo, send a new action with the same target and emoji and `"action":"remove"`. Avoid toggles.
- Require nonblank string `text` containing the reply or full replacement text. Empty text does not delete. Quote an attachment by message ID without uploading it again or copying file keys.

**2. Use the ordinary send function**

1. Generate a fresh non-nil outer `message_id` for each action. Track pending UI changes by that ID and mark or roll back failed previews. Keep the original send record.
2. Discover devices and prepare sessions as for normal messages. Use one action ID across B1, B2 and A's other device A2. Encrypt separately and send one frame per target. Apply locally on A1 without sending to itself. The server does not fan out. Preserve normal conversation context for self-sync and defer ambiguous targets.
3. Authenticated-encrypt the UTF-8 bytes and standard-Base64 encode the complete packet. Replace both placeholders below with real values for A1's edit to B1. Never Base64 plaintext directly or expose action fields in the outer frame.

```json
{
  "type": "chat.newTextMessage",
  "authorization": "Bearer ACCESS_TOKEN",
  "sender_device_id": "f7ab7d41-9955-4a73-922d-7b7a80ebdac4",
  "recipient_device_id": "6b73d84c-f23f-4932-8b4c-d320913914e3",
  "message_id": "d11c9c76-88ce-4fed-b085-81720a4cbb17",
  "protocol_version": "<SESSION_PROTOCOL_VERSION>",
  "packet_base64": "<BASE64_OF_AUTHENTICATED_PACKET>"
}
```

4. Persist each target's protocol version and packet. Handle `newTextMessage.result` as ordinary storage confirmation for that device. On timeout reuse the device pair, ID, version and exact packet. Re-encryption can cause `envelope_conflict`. Treat `duplicate=true` as success without reapplying. A subsequent edit or removal gets a fresh ID.

**3. Share one receive function**

1. Pass `Online_Sync.envelope` and each item of `chat.sync.envelope.result.envelopes[]` to the same function. On startup, reconnect or catch-up use `chat.sync.envelope` as in 18.10. No type-specific fetch is needed.
2. Check the recipient, deduplicate by `envelope_id` and durably store the envelope and pending ACK. Send `chat.envelopes.ack` with envelope IDs per 18.11 and check `acknowledged_ids`. Storage suffices even when the target is missing. Advance each sender's cursor to the highest saved page `seq`, preserving other cursors. Repeat while `has_more=true`. A live delivery must not skip older pages.
3. Use normal Base64 decoding, device session selection and authenticated decryption. Never advance the ratchet twice for an already decrypted envelope. On authentication failure neither execute nor display plaintext. Identify the actor from the verified sending device's account, never a body claim.
4. Deduplicate by conversation, actor and action `message_id`, including local previews. Persist pending actions by target ID and retry when the original arrives. Reject ambiguous, unauthorized or cross-conversation changes. Commit local changes and processed markers together.

**4. Apply the decrypted type**

| Type | Local effect | Timeline |
|---|---|---|
| `message.emoji_reaction` | Maintain a set keyed by target, actor account and emoji. Add once or remove only the actor's own reaction. Removing an absent entry does nothing | Refresh the target without a bubble or unread increment |
| `message.reply_to_message` | Create a text message under the action ID with a linked preview and jump action. If missing, show the reply with “Original unavailable” and fill only the preview later | Use the reply's own `created_at` and normal unread rules |
| `message.edit` | Require the original author account. Replace only text or reply body, retain quote links, mark edited. Preserve author, attachments and reactions | Keep original ID, `created_at` and position without another bubble or unread increment |

**Compatibility and checks**

- Keep existing text and attachment decoders. Use a distinct structured content branch. If legacy text can contain arbitrary JSON, distinguish actions using the client's content discriminator before encryption. Without a discriminator identical pasted JSON is ambiguous. Agree on framing before enabling actions and never execute based on a `type` key alone. Preserve unsupported or malformed action packets and ignore or show an unsupported placeholder without mutating the target.
- Historical messages need a stable ID and verified author. Older clients may show raw JSON or fail to decode. If legacy display matters, gate actions on support across relevant devices, otherwise send a plain reply or disable the action. This API has no capability negotiation. Ordinary APNs alerts may still fire for edits and reactions.
- For successive edits or changes to the same reaction from one sending device, track the last device-pair `seq` per affected item even after removal. Prevent stale replay. Neither cross-pair sequence comparisons nor decryption time provide global ordering. Concurrent edits across devices may diverge in v1.
- Test B1 online and B2 offline. A's edit should update B1 in place and B2 after sync. Reply, add and remove a reaction from B1, replay the page and verify one reply and no reaction. Deliver an edit before its original and verify the final text. Reject B editing A's message.

#### 18.3.2 Revoke a sent message · chat.deleteMessage

**Update the receive model first.** Live and paginated envelopes may omit ciphertext. Inspect `event_type` before requiring `packet_base64`. Legacy decoders may fail the entire page. Deploy compatible readers before enabling the action.

**1. Send a request**

Offer “Delete for everyone” on the author's own messages. Do not call this route for local hiding. Wait for at least one committed delivery and stop pending sends and retries for this message. Send one top-level frame over the authenticated WebSocket, without a payload wrapper, per-device loop or chat encryption.

```json
{
  "type": "chat.deleteMessage",
  "authorization": "Bearer ACCESS_TOKEN",
  "request_id": "11111111-1111-4111-8111-111111111111",
  "device_id": "f7ab7d41-9955-4a73-922d-7b7a80ebdac4",
  "target_message_id": "4ffded1c-d415-4adb-a888-703116dc192e"
}
```

- Use three non-nil UUIDs. Persist the generated `request_id` with the pending action. Use the current session's `device_id`, which may be another active device of the author.
- Use the bubble's original logical `message_id` as `target_message_id` even after editing. To revoke a reply, use the reply's own ID. Never substitute an edit ID, quoted target, envelope ID or sequence.
- Matching covers all original envelopes by author account and target ID without a conversation filter. Generate a fresh UUID per logical message and share only across its device copies and retries. There is no current time limit. Omit recipients, ciphertext and attachment lists.

**2. Handle the sender result**

```json
{
  "type": "chat.deleteMessage.result",
  "success": true,
  "request_id": "11111111-1111-4111-8111-111111111111",
  "target_message_id": "4ffded1c-d415-4adb-a888-703116dc192e",
  "duplicate": false
}
```

Mark the action pending. Match by type, request and target instead of frame order. On success perform step 5 locally without waiting for a push. Never ACK a result frame. Commit confirms persistence, not erasure on every device.

- `duplicate=true` is also success. The server checks existing revokes by account and target, without another push. The request ID correlates replies. After timeout or disconnect retry the pending request with the same IDs. Never restore text already revoked by a push.
- On failure read `error.code`. Do not treat `message_unavailable` (missing or unauthorized) as success. For `invalid_request` check fields, for `session_device_mismatch` check session ownership. Retry `server_busy` or `internal_server_error` with bounded backoff. An error does not prove rollback.
- Early failures may omit either ID. Authentication errors may use top-level `type=error`. Serialize revoke requests per connection, refresh expired credentials as usual and never change unrelated bubbles on uncorrelated errors.

**3. Live delivery**

```json
{
  "type": "Online_Sync",
  "success": true,
  "duplicate": false,
  "recipientDeviceId": "947b5e0c-4a11-56d9-8eb0-d16f22edfe24",
  "seq": 14,
  "created_at": 1797463030000,
  "envelope": {
    "envelope_id": "eeeeeeee-eeee-4eee-8eee-eeeeeeeeee01",
    "message_id": "bbbbbbbb-bbbb-4bbb-8bbb-bbbbbbbbbbbb",
    "sender_device_id": "f7ab7d41-9955-4a73-922d-7b7a80ebdac4",
    "recipient_device_id": "947b5e0c-4a11-56d9-8eb0-d16f22edfe24",
    "event_type": "revoke",
    "target_message_id": "4ffded1c-d415-4adb-a888-703116dc192e",
    "seq": 14,
    "created_at": 1797463030000
  }
}
```

The Worker routes by recipient device. Events follow original delivery paths and also reach the originating device for cross-device revocation. No broadcast to newly registered devices or ordinary APNs alert is triggered. The requester may receive an event as well. Pass `Online_Sync.envelope` to step 5 regardless of order. Recover missed events through sync.

**4. Offline catch-up and pagination**

Use 18.10 at startup, reconnect and catch-up. Start with `cursors: []`, then include all persisted sender cursors. Here the last cursor is 12. The deleted original at 13 leaves a valid gap before 14.

```json
{
  "type": "chat.sync.envelope",
  "authorization": "Bearer ACCESS_TOKEN",
  "device_id": "947b5e0c-4a11-56d9-8eb0-d16f22edfe24",
  "cursors": [
    {
      "peer_device_id": "f7ab7d41-9955-4a73-922d-7b7a80ebdac4",
      "after_seq": 12
    }
  ]
}
```

```json
{
  "type": "chat.sync.envelope.result",
  "success": true,
  "device_id": "947b5e0c-4a11-56d9-8eb0-d16f22edfe24",
  "count": 1,
  "has_more": false,
  "envelopes": [
    {
      "envelope_id": "eeeeeeee-eeee-4eee-8eee-eeeeeeeeee01",
      "message_id": "bbbbbbbb-bbbb-4bbb-8bbb-bbbbbbbbbbbb",
      "sender_device_id": "f7ab7d41-9955-4a73-922d-7b7a80ebdac4",
      "recipient_device_id": "947b5e0c-4a11-56d9-8eb0-d16f22edfe24",
      "event_type": "revoke",
      "target_message_id": "4ffded1c-d415-4adb-a888-703116dc192e",
      "seq": 14,
      "created_at": 1797463030000
    }
  ]
}
```

Pass every item in `envelopes[]` to the same handler. After durable page and pending-action storage, advance each sender's cursor to its largest saved page sequence, preserving other senders. Repeat while `has_more=true`. Do not wait for gaps or advance past unseen history using live deliveries, send results or ACKs.

**5. Shared receive and local processing**

1. Check recipient and deduplicate by `envelope_id`. Missing, null or `message` event types follow ordinary decryption. Only a server envelope marked `revoke` triggers this action. Preserve unknown events without deletion. Never interpret JSON pasted into chat as a server event.
2. Revoke envelopes omit `packet_base64`, `protocol_version` and `attachment_ids`. Skip decryption and ratchet advancement. Do not append bubbles or increment unread counts. The event's `message_id` identifies the revoke. Clear the original identified by `target_message_id`. The sender device is the route origin and may differ from the requesting device.
3. Scope matching by current account and verified original author using trusted device ownership. If the target or ownership is unknown, persist a pending tombstone and suppress matching content once verified. Never delete globally by UUID. The event timestamp cannot recover the original bubble position.
4. Atomically store the tombstone, processed marker and pending ACK. Clear body, edits, reactions, search and list previews. Preserve independent replies with a revoked quote placeholder. Keep the original position and timestamp if known. Recheck tombstones before saving asynchronous decryption results. Late edits, duplicate events and repeated results must not restore content.
5. After durable storage ACK the **revoke envelope ID** per 18.11, even on redelivery. Check `acknowledged_ids`. Once a corresponding revoke is confirmed, retire the original deleted envelope's pending ACK if that ID no longer returns.

```json
{
  "type": "chat.envelopes.ack",
  "authorization": "Bearer ACCESS_TOKEN",
  "device_id": "947b5e0c-4a11-56d9-8eb0-d16f22edfe24",
  "envelope_ids": [
    "eeeeeeee-eeee-4eee-8eee-eeeeeeeeee01"
  ]
}
```

**Acceptance and limits**. Send from A1 with B1 online and B2 offline. Revoke from A2. Check local removal on A2, live updates on A1 and B1, and a durable tombstone and ACK on B2 even without the original. A retry should succeed without another push. Send a subsequent ordinary message to verify decryption across the skipped packet. Only original envelopes matching the target ID are deleted. Separate encrypted edits, quote copies and attachment files remain. Filter replay using tombstones. Erasure from old clients or exported copies is not guaranteed.

### 18.4 Authorization and ordering

user_id comes from the token; sender_device_id is merely a requested sending identity. The storage transaction checks/locks sender ownership, active devices and accounts, both directional friendship records for different accounts. Different devices of the same account are allowed without friendship rows. Sending to the same device is rejected. The sender must match the current WebSocket session device.

A canonical unordered device-pair transaction advisory lock protects MAX(seq)+1 allocation. A1→B1 and B1→A1 share a sequence; other pairs have independent sequences starting at1. seq is an integer, not a timestamp, cryptographic counter or global synchronization watermark.

Success is returned after commit, even if Bob is offline. See 18.13 for live delivery. Review the schema in [prepare-envelope-message-storage.sql](prepare-envelope-message-storage.sql). message_id must no longer reference app.message(id); an old FK can produce23503 mapped to internal_server_error. This documentation update does not execute migrations.

### 18.5 Successful storage and retry

```json
{"type":"newTextMessage.result","success":true,"duplicate":false,"message_id":"4ffded1c-d415-4adb-a888-703116dc192e","envelope_id":"eeeeeeee-eeee-4eee-8eee-eeeeeeeeeeee","seq":1}
```

```json
{"type":"newTextMessage.result","success":true,"duplicate":true,"message_id":"4ffded1c-d415-4adb-a888-703116dc192e","envelope_id":"eeeeeeee-eeee-4eee-8eee-eeeeeeeeeeee","seq":1}
```

Retry scope is(sender_device_id, recipient_device_id, message_id). Matching protocol_version and decoded packet returns the original envelope_id/seq without another insert. Changed content produces envelope_conflict. Reusing message_id for another recipient is a separate scope.

success means persisted, not delivered, decrypted or read. Permission checks precede retry lookup, so revocation/friend removal can deny a previously saved request. Do not delete the highest-sequence row without preserving a watermark: MAX+1 could reuse its sequence.

### 18.6 Error responses: two actual shapes

Common object/authentication errors have no success/message fields and may arrive before enqueueing or from a Task:

```json
{"type":"error","error":{"code":"missing_authorization"}}
```

| code | Trigger |
|---|---|
| invalid_payload | Application payload is not a JSON object |
| missing_authorization | Authorization fields missing or not strings |
| invalid_access_token | Empty string, wrong prefix or failed token validation |
| access_token_expired | Expired token |
| accessToken_do_not_match_session | Token user differs from bound Session user; spelling/case is intentional |
| device_do_not_match_session | Task DB check rejects Session device ownership, existence or device/account state |
| invalid_request | Missing/non-string type, after valid-token checks |
| database_unavailable | Task identity check encounters a connection/SQLSTATE 08 error |
| retry_later | Task identity check encounters 40001 / 40P01; no Service transaction retry at this stage |
| internal_server_error | Other database/standard exception during Task identity checks |

A missing/invalid request-device UUID returns the route-specific result with success=false and invalid_request; a valid UUID differing from the Session device returns session_device_mismatch with message Request device must match this WebSocket session. Sync and ACK use their own result types, not newTextMessage.result. Common identity errors carry no request correlation ID; handle type=error as well as route results.

Formal message validation/business errors:

```json
{"type":"newTextMessage.result","success":false,"error":{"code":"send_permission_denied","message":"Sender or recipient is not permitted"}}
```

| code | Meaning / message |
|---|---|
| invalid_request | Specific parser description, or Invalid message fields from Service |
| send_permission_denied | Sender or recipient is not permitted |
| envelope_conflict | Message identifier already exists with different content |
| database_unavailable | Retry later with the same message identifier and packet |
| retry_later | Same retry advice; bounded transaction attempts exhausted |
| server_busy | Service task was not queued |
| internal_server_error | Missing storage result / Unable to save message / Unable to process message / Unable to parse message |

These are application messages, not HTTP status codes. Failures generally lack message_id, envelope_id, seq and request_id; clients cannot assume UUID correlation for concurrent failures. Branch on code, not display message. Connection failure at commit or response timeout does not prove nothing was persisted.

Retries keep the original message_id, recipient, protocol_version and packet. Do not encrypt again under the old identifier. Service attempts at most3 whole transactions for40001,40P01 and identified envelope primary-key UUID collisions. SQLSTATE is not returned to clients. Do not bypass conflicts by blindly replacing identifiers.

### 18.7 Test route and incomplete invalid-input handling

```json
{"type":"chat.newTextMessage_Test","authorization":"Bearer ACCESS_TOKEN","id":"test-1","message":"hello"}
```

```json
{"type":"newTextMessage.result","success":true,"id":"test-1"}
```

The test route verifies Session identity inside its Task, then calls printId only: no envelope persistence, sequence, sending-device or friendship validation. id/message should be strings, but direct field conversions lack comprehensive error replies; task exceptions can produce only logs.

Unknown string type reaches UnKnown without a reply: **unsupported_type is not emitted**. Missing/non-string type returns common error / invalid_request after valid-token and Session-user checks. Test-route enqueue rejection returns newTextMessage.result with success=false and server_busy.

### 18.8 Ping, Pong, Close and disconnects

See section 29.16 for the call workflow after Pong timeout.

| Opcode | Handling |
|---|---|
| Ping0x9 | Queue Pong with the same payload; bypass business authentication |
| Pong0xA | Clear pending Pong and update activity; payload correspondence is not checked |
| Close0x8 | Queue a Close echo, then close the connection |

Control frames require FIN=1 and≤125 bytes; Close length1 is invalid. Protocol errors, missing mask, RSV, oversize and unsupported fragmentation follow the close/error path, not JSON business replies.

Heartbeat checks run every5 seconds. After more than30 seconds of inactivity with no pending Pong, the server sends an empty Ping. At10 seconds waiting for Pong it removes the connection, subject to timer granularity. Application activity does not clear an already pending Pong requirement. Respond with a WebSocket Pong frame, not a JSON string.

Reply tasks return to the original Worker and validate fd/session_id to prevent descriptor reuse. Closed connections may lose replies; retry the stable request rather than assuming a rollback.

### 18.9 Client sequence and unimplemented interfaces

HTTP login→login_ticket→verify/register device→save token→verify sender device→fetch_friends for Bob's real account UUID→friend_devices→fetch bundle/prekey as needed and encrypt locally→WebSocket upgrade→chat.newTextMessage→handle result/error. Refresh/login uses existing HTTP routes; there is no WebSocket refresh route.

Receiving flow: HTTP login → authenticated upgrade → chat.sync.envelope → durably save envelopes and per-sender cursors → chat.envelopes.ack → compare acknowledged_ids → repeat with all updated cursors while has_more=true. Previously unknown senders need no initial cursor entry.

Implemented: device-bound sessions, online registry and cross-Worker push. Batch submission, read/decryption receipts and proactive disconnect after device revocation are not implemented. Proposed message types in design documents are not aliases for implemented routes. Worker application logs still include authorization; this documentation update does not redact logs.

### 18.10 Paginated synchronization: chat.sync.envelope

Request:

```json
{
  "type": "chat.sync.envelope",
  "authorization": "Bearer ACCESS_TOKEN",
  "device_id": "947b5e0c-4a11-56d9-8eb0-d16f22edfe24",
  "cursors": [
    {"peer_device_id": "f7ab7d41-9955-4a73-922d-7b7a80ebdac4", "after_seq": 12}
  ]
}
```

| Field | Rule |
|---|---|
| device_id | Non-nil UUID string of the authenticated user's active receiving device |
| cursors | Required array; [] for initial synchronization; at most1000 entries |
| peer_device_id | Non-nil sender device UUID, unique within the request and different from device_id |
| after_seq | JSON integer from0 to9223372036854775807; no strings, fractions or negatives |

Returns only envelopes addressed to device_id with seq greater than that sender's after_seq. Missing senders default to0, allowing discovery of first-time senders; explicit0 also fetches all stored incoming envelopes for that sender. The transaction validates device ownership, active device and active account. No current friendship check is required for previously accepted messages.

Success:

```json
{
  "type": "chat.sync.envelope.result",
  "success": true,
  "device_id": "947b5e0c-4a11-56d9-8eb0-d16f22edfe24",
  "count": 1,
  "has_more": false,
  "envelopes": [
    {
      "envelope_id": "eeeeeeee-eeee-4eee-8eee-eeeeeeeeeeee",
      "message_id": "4ffded1c-d415-4adb-a888-703116dc192e",
      "sender_device_id": "f7ab7d41-9955-4a73-922d-7b7a80ebdac4",
      "recipient_device_id": "947b5e0c-4a11-56d9-8eb0-d16f22edfe24",
      "protocol_version": "TEST-OPAQUE-v1",
      "created_at": 1797463022460,
      "packet_base64": "AQID",
      "seq": 13
    }
  ]
}
```

count equals envelopes.length. No matches is success=true, count=0, envelopes=[], has_more=false. A page contains at most100 envelopes and has an estimated Base64 JSON budget of512KiB; there is no client limit parameter. Ordering is sender_device_id, seq, envelope_id, not a global chronological timeline. packet_base64 is standard Base64 of the complete protocol packet; AQID is test bytes. Each envelope includes integer created_at in Unix milliseconds from the stored envelope. Sort the chat view by created_at, then message_id. Continue using seq cursors for synchronization. Text and attachment envelopes use the same field.

After saving a page, advance each sender's cursor to the largest saved incoming seq, retain other cursors, and request another page if has_more=true. Both directions share a device-pair sequence, so incoming sequences can have gaps. Never advance incoming cursors using outgoing storage receipts. has_more=false describes this query, not future arrivals.

Synchronization neither sets nor filters by received_at. Repeating cursors may return already acknowledged envelopes; deduplicate by envelope_id. Persist envelopes and cursors reliably, and recover pending ACKs after a crash. ACK success does not advance a server synchronization cursor.

#### Client guidance on message storage and privacy

**Suggested user-facing text**

> **Message storage and privacy**
>
> Messages are end-to-end encrypted. Seven days after your device confirms receipt, the server begins removing delivered encrypted copies in batches. This does not delete chats on your device.
>
> Chat history is stored primarily on your device. You may be unable to recover it after uninstalling the app, switching devices or clearing local data.

**When to display the notice**

- Show a brief notice once after registration and on the first sign-in on a new device.
- Before clearing local chats, warn that recovery may be impossible and offer a Cancel option.
- Keep the full notice under Settings → Chats → Message Storage. Avoid repeating it under each message.

**Client implementation**

1. For both live pushes and offline sync, durably store the envelope and pending acknowledgment before sending `chat.envelopes.ack`. ACK confirms receipt only. Reading, successful decryption and attachment download are separate events.
2. Each recipient device has its own retention window. Ordinary envelopes, including file messages, become eligible for batch cleanup seven days after the first ACK sets `received_at`. Repeated ACKs do not extend this window. The task preserves unacknowledged copies, the highest `seq` envelope per device pair and revocation events. It leaves attachment files intact. Do not expire local history on this schedule or promise complete erasure on day seven.
3. Save cursors per sending device and advance them from durably stored sync pages. Allow gaps. Do not reset a cursor on a gap or skip older pages based on live pushes. Both directions share `MAX(seq) + 1` per device pair. If the cursor reached 100 and the server cleared the pair and restarted at 1, `seq > 100` would miss new messages. Keeping the highest sequence prevents this.
4. After cleanup, repeated ACKs, duplicate detection and recall routing to that device may no longer work for the removed envelope. Do not resend the original message to repair a missing ACK or assume that a successful recall erased every local copy.

### 18.11 Batch receipt acknowledgment: chat.envelopes.ack

Send after durable local storage. Receipt is neither successful decryption nor a read receipt.

```json
{
  "type": "chat.envelopes.ack",
  "authorization": "Bearer ACCESS_TOKEN",
  "device_id": "947b5e0c-4a11-56d9-8eb0-d16f22edfe24",
  "envelope_ids": ["eeeeeeee-eeee-4eee-8eee-eeeeeeeeeeee"]
}
```
```json
{
  "type": "chat.envelopes.ack.result",
  "success": true,
  "device_id": "947b5e0c-4a11-56d9-8eb0-d16f22edfe24",
  "count": 1,
  "acknowledged_ids": ["eeeeeeee-eeee-4eee-8eee-eeeeeeeeeeee"]
}
```

envelope_ids is required:1–100 unique non-nil UUID strings. In one transaction, validate active device ownership and active account, then update only envelopes addressed to that device. received_at uses server CURRENT_TIMESTAMP and COALESCE preserves the first timestamp. Success is sent after commit. Repeated ACKs return matching IDs; decrypted_at is unchanged. No current friendship check is required.

Unknown/foreign IDs are omitted, and count may be zero. Partial matches still return success=true. acknowledged_ids order is unspecified; compare sets before considering every requested envelope acknowledged. Retry failures or uncertain results with the same IDs.

### 18.12 Synchronization and acknowledgment errors

```json
{"type":"chat.envelopes.ack.result","success":false,"error":{"code":"ack_permission_denied","message":"Device must belong to the authenticated user and be active"}}
```

Synchronization failures use chat.sync.envelope.result; acknowledgment failures use chat.envelopes.ack.result. Both include success=false and error.code/message. Authentication before routing uses the common type=error structure in18.6.

| Code | Meaning |
|---|---|
| invalid_request | Both: missing/invalid fields, ranges or duplicate IDs |
| sync_permission_denied | Sync: device ownership/active state or account check failed |
| ack_permission_denied | ACK: same device/account restrictions |
| database_unavailable | Both: database connection unavailable; retry the same request |
| retry_later | Both: serialization conflict/deadlock; retry original cursors/IDs |
| internal_server_error | Both: other storage/processing failure |
| server_busy | Both: task could not be queued |

Neither route has request_id. Execute synchronization and ACK requests sequentially on a connection so errors can be correlated.

### 18.13 Online push: client reception and processing

#### Connect the receiving device

Log in through HTTP for login_ticket, then verify/register a device for access_token and device_id, then connect to `ws://localhost:8081/` locally or the deployed WSS endpoint such as `wss://aittelegramapi.uk/`. Supply handshake headers `Authorization: Bearer ACCESS_TOKEN` and `deviceID: DEVICE_UUID`. Current code reads deviceID, not X-Device-Id; ensure proxies forward it. Header lookup is case-insensitive; use deviceID consistently. The old device_id header is no longer the handshake device header. JSON fields remain device_id or the endpoint-specific sender_device_id/recipient_device_id.

The server derives user_id from the token and verifies device ownership, active device and active account before registering the bound Session. Do not supply user_id as proof of identity. Token errors return401; device errors return403 with device_not_found, device_not_active or device_not_owned. Missing/malformed device_id and database exceptions currently reach the handshake exception boundary and close the connection without a guaranteed structured HTTP error.

Keep one receive loop running during sends, sync and ACKs. Use a WebSocket library that handles Ping/Pong.

#### Actual pushed message

After committing a new envelope, the server sends an unsolicited Text JSON message:

```json
{
  "type": "Online_Sync",
  "success": true,
  "duplicate": false,
  "recipientDeviceId": "6b73d84c-f23f-4932-8b4c-d320913914e3",
  "seq": 13,
  "envelope": {
    "message_id": "4ffded1c-d415-4adb-a888-703116dc192e",
    "envelope_id": "eeeeeeee-eeee-4eee-8eee-eeeeeeeeeeee",
    "sender_device_id": "f7ab7d41-9955-4a73-922d-7b7a80ebdac4",
    "recipient_device_id": "6b73d84c-f23f-4932-8b4c-d320913914e3",
    "protocol_version": "TEST-OPAQUE-v1",
    "created_at": 1797463022460,
    "packet_base64": "AQID",
    "seq": 13
  }
}
```

| Field | Meaning |
|---|---|
| type | Exact emitted value Online_Sync; internal Worker also accepts online_sync, but that is not the emitted spelling |
| success / duplicate | Currently true / false for a newly stored envelope; not receipt, decryption or read confirmation |
| recipientDeviceId / seq | Equal the corresponding envelope fields |
| envelope.envelope_id | Local deduplication key and ACK identifier |
| envelope.message_id | Sender retry identifier, not a substitute for envelope deduplication |
| envelope.sender_device_id / recipient_device_id | Source and target devices; target must match the local connected device |
| envelope.protocol_version | Protocol packet parsing version |
| envelope.packet_base64 | Standard Base64 of the complete protocol packet; AQID is test bytes |
| envelope.seq | Shared bidirectional device-pair sequence, not a global sequence or ratchet counter |

The push includes created_at and excludes tokens, private keys and plaintext. The sender separately receives newTextMessage.result; the recipient receives Online_Sync. Duplicate submissions currently return duplicate=true to the sender without another push.

#### Dispatch incoming JSON by type

| Type | Action |
|---|---|
| Online_Sync | Process the single envelope |
| chat.sync.envelope.result | Process envelopes, then pagination/cursors |
| newTextMessage.result | Update outgoing storage state, not recipient delivery state |
| chat.envelopes.ack.result | Clear only pending IDs present in acknowledged_ids |
| error | Handle common authentication/format errors by error.code |

Pushes may arrive between a request and its response. Never assume the next received JSON is the response to the last request. Dispatch by type first. Sync and ACK omit request_id. Keep same-type requests ordered so failures can be correlated.

#### Store, deduplicate, decrypt and acknowledge

1. Validate the target device and fields; look up envelope_id locally.
2. Check event_type first. For revoke follow 18.3.2 and skip ciphertext decoding and decryption. For ordinary messages decode packet_base64 into raw bytes. Use the same processing path for synchronized and pushed envelopes.
3. Durably save the complete envelope and pending ACK in a local transaction. Do not display or ratchet-decrypt duplicates twice; duplicates may be acknowledged again.
4. Use sender_device_id and protocol rules to select/create the client session and decrypt. The server does not establish the client cryptographic session. Follow the protocol library's out-of-order rules.
5. After durable storage, ACK immediately or batch1–100 envelopes. Receipt ACK need not wait for decryption. Network receipt or in-memory storage alone is insufficient.

```json
{
  "type": "chat.envelopes.ack",
  "authorization": "Bearer ACCESS_TOKEN",
  "device_id": "6b73d84c-f23f-4932-8b4c-d320913914e3",
  "envelope_ids": ["eeeeeeee-eeee-4eee-8eee-eeeeeeeeeeee"]
}
```

Compare acknowledged_ids as a set and remove only confirmed pending ACKs. Retain and retry the same IDs on failure, timeout or reconnect. Repeated ACKs preserve the first received_at. Keep ciphertext on decryption failure; receipt is not proof of successful decryption.

#### Do not advance sync cursors from push maxima

Pushes and synchronization can interleave; concurrent push queueing is not guaranteed to follow seq order. If your sync cursor is12 and push15 arrives first,13/14 may still be missing. Setting after_seq=15 would skip them.

Keep locally stored envelopes separate from synchronization watermarks. Save/display/ACK pushes, but do not advance sync watermarks solely from the maximum pushed seq. On connect/reconnect, sync from the persisted watermark, deduplicate, and advance after processing each returned page. Bidirectional sequences can legitimately have gaps caused by outgoing messages, so integer continuity and outgoing receipts cannot determine incoming progress.

#### Disconnect and delivery semantics

Pool locates the target Worker; its queued task checks fd, session_id and device before buffering output. Offline/closing/stale sessions may drop the push without rolling back committed storage or setting received_at. A sender's successful receipt does not guarantee recipient delivery.

Start/reconnect flow: valid token → upgrade with the deviceID header → start receive loop → paginate from persisted cursors → deduplicate/store → send/retry ACKs. Handle subsequent pushes and sync again when recovery is needed.

One device has one directory entry; a new connection replaces the index but does not automatically close the old connection or broadcast to all its connections. Token expiry does not currently actively close an established Session, but application sync/ACK requests still authenticate. Refresh via HTTP for later requests and use the new token on reconnect. Revocation now broadcasts closure to all Workers and waits with a deadline; repeated revocation retries closure. main dependency wiring is fixed. See Section 19 for 200/202 and websocket_closed semantics.

## 19. Revoke a device

### POST /revoke_device

Protected endpoint requiring `Authorization: Bearer ACCESS_TOKEN`. The user comes from the token, not a body user_id. Revokes an owned active device without deleting its record, historical keys or envelopes.

Field names are case-sensitive. The request preserves `deviceID` (not `device_id`); the response uses `device_id`.

```json
{
  "deviceID": "6b73d84c-f23f-4932-8b4c-d320913914e3",
  "password": "YOUR_CURRENT_PASSWORD"
}
```

password must be a non-empty string and is verified exactly as supplied, without trimming. deviceID must be a standard hyphenated, non-nil UUID. Additional fields are ignored.

HTTP 200 confirms revocation and server closure; 202 means closure is not yet confirmed. Content-Type application/json.

```json
{
  "device_id": "6b73d84c-f23f-4932-8b4c-d320913914e3",
  "status": "revoked",
"already_revoked": false,
  "websocket_closed": true
}
```

Repeating the request still checks the password and ownership. It returns already_revoked=true and preserves the original revoked_at. Retry the same device ID after timeouts or uncertain commit outcomes.

| HTTP | error.code | Meaning |
| --- | --- | --- |
| 400 | missing_request_body | Empty request body |
| 400 | invalid_json | Invalid JSON or not an object |
| 400 | missing_password | Missing, non-string or empty password |
| 400 | missing_deviceID | Missing, non-string or empty deviceID |
| 400 | invalid_deviceID | Malformed or nil UUID |
| 401 | invalid_access_token / access_token_expired | Rejected by authentication before the Handler; expiry classification depends on the existing verifier |
| 403 | invalid_password | Password verification failed |
| 403 | device_not_owned | Device belongs to another user |
| 404 | user_not_found | Password login record not found |
| 404 | device_not_found | Device does not exist |
| 409 | device_not_active | Pending or another non-active, non-revoked state |
| 503 | database_unavailable | Connection failure; commit outcome may be uncertain |
| 503 | retry_later | Serialization failure or deadlock; retry |
| 500 | revoke_device_failed | Other database or internal failure |

Errors use the common error object in Section 3. After input validation, password verification precedes device ownership/state checks.

#### Concurrency and limitations

Revocation locks the device row and updates status/revoked_at. Prekey upload and envelope writes lock and check the active device within their transactions. A writer that acquired its lock first may finish before revocation; new operations after revocation commits cannot pass the state check. This is not a database trigger preventing arbitrary direct SQL inserts.

**This is not a global access-token blacklist.** Refresh tokens are device-bound and revoked with the device; existing access tokens do not immediately expire. Revocation waits for all local Workers: 200 confirms server closure; 202 means closure is not yet confirmed. Previously buffered output may still arrive before closure. Account-level Bearer endpoints may still accept old tokens; new-device registration requires a login_ticket. New handshakes and operations that validate device status reject the revoked device.

#### Windows PowerShell test

Use a disposable test device; this endpoint cannot reactivate it. The example uses the domain. For direct access to the current main, use http://localhost:8081.

```powershell
$baseUrl = "https://aittelegramapi.uk"
$token = Read-Host "Access Token"
$deviceId = Read-Host "Test device UUID to revoke"
$securePassword = Read-Host "Current password" -AsSecureString
$password = [System.Net.NetworkCredential]::new("", $securePassword).Password
$body = @{ deviceID = $deviceId; password = $password } | ConvertTo-Json -Compress
try {
    Invoke-RestMethod -Method Post -Uri "$baseUrl/revoke_device" -Headers @{ Authorization = "Bearer $token" } -ContentType "application/json" -Body $body
    # Repeat: expect already_revoked=true.
    Invoke-RestMethod -Method Post -Uri "$baseUrl/revoke_device" -Headers @{ Authorization = "Bearer $token" } -ContentType "application/json" -Body $body
} finally {
    Remove-Variable password, body, token, securePassword -ErrorAction SilentlyContinue
}
```

Also test empty bodies, malformed JSON/UUIDs, wrong passwords, foreign/missing/pending devices, database failures and concurrent revocation versus prekey upload/message writes. No live endpoint requests were executed for this documentation.

### 19.1 Closure completion and call chain

Both initial and repeated revocation execute: confirm database revoked → broadcast to all Workers → scan all sessions owned by that user/device → stop application traffic → queue Close → remove sockets and complete promises → aggregate results → HTTP response.

main now constructs Pool before Handler and passes its reference. Pool releases its mutex before waiting so Worker index cleanup cannot deadlock. No matching sessions counts as closed.

- HTTP 200: status=revoked, websocket_closed=true. All Workers confirmed removal of matching server sessions, or there were none.
- HTTP 202: status=revoked, websocket_closed=false. Revocation committed, but shutdown, enqueue failure or timeout prevented confirmation. Stop using this device; retry the same device/password. Already-revoked requests also retry closure.
- Pool uses a shared 8-second wait deadline after task submission. Worker close deadline is 2 seconds, checked by the existing 5-second timer. A blocked Worker can delay enforcement; no hard real-time guarantee.
- Application-private Close code 4001 carries UTF-8 reason device_revoked. Output is drained before socket removal; this is not a remote logout acknowledgment protocol. Network errors, timeout or an already-closing session can prevent reason delivery.
- Every same-device session is scanned, not only the latest online index entry. Handshake and revocation tasks run serially on each Worker: in-progress handshakes register before the scan; later handshakes check committed database revocation.
- Closing sessions reject new business reads, pushes and ordinary replies. Previously committed operations are not undone; previously buffered output may precede Close.
- websocket_closed confirms cleanup in this server process only, not client receipt, logout or token erasure. Multiple backend instances still need cross-instance coordination.

Unconfirmed closure (202):

```json
{"device_id":"6b73d84c-f23f-4932-8b4c-d320913914e3","status":"revoked","already_revoked":false,"websocket_closed":false}
```

### 19.2 Required iOS logout

**After confirming revocation and WebSocket closure/local termination, the affected iOS device must log out and delete both Access Token and Refresh Token for that login session, from memory and persistent stores such as Keychain.**

- Self-revocation: status=revoked in either 200 or 202 confirms revocation. Immediately stop sends, refresh, reconnect and automatic login. 200 confirms server cleanup; for 202, wait a bounded time and cancel the local connection. Never keep using tokens while waiting.
- Close code 4001 with reason device_revoked: terminate the corresponding current login session, clear credentials and request login. A stale connection callback must not clear a newer login session.
- Handle `auth.session_revoked` (`password_changed`) or Close code `4002` as described in section 4.6. Code `4001` remains reserved for device revocation.
- A revoking B must not log A out. HTTP responds to A; B handles its own Close notification. A cannot claim that B erased credentials.
- A missing Close reason or generic network failure is not proof of revocation. An explicit identity rejection is needed for recovery. Handshake device_not_active covers several invalid states and iOS access to handshake JSON remains unverified; no dedicated status endpoint exists yet.
- Stop the receive task and release WebSocket; delete both tokens and cached headers; cancel refresh/reconnect tasks; guard against late refresh responses restoring credentials; show login. Persistent deletion failure needs retry with credential use disabled.
- Early token deletion on confirmed revocation is acceptable. Do not automatically delete history or encryption keys.
- Offline/suspended B cannot erase credentials immediately. Client cleanup does not revoke server-side JWTs or refresh tokens, which remain unbound to devices.

Acceptance: multiple same-device connections, repeat/offline revocation, slow-client timeout/202, fd reuse, either HTTP/disconnect ordering, ordinary network failure, A remaining logged in, and late refresh responses. Build and live two-client verification remain outstanding.

## 20. Same-account device sessions and delivery

1. A1 lists its own active devices with POST /user_devices and {}, then excludes A1 itself.
2. For each target A2, fetch its bundle and claim a prekey only when needed. The client verifies key material and establishes a device-to-device encrypted session locally. This is not another WebSocket upgrade; each device connects to the server using its own deviceID.
3. A1 encrypts a separate envelope for A2 and submits chat.newTextMessage with sender_device_id=A1 and recipient_device_id=A2. The server does not re-encrypt or automatically fan out messages. Sending a message to B and synchronizing it to A2 requires separate target-specific ciphertexts. Existing idempotency keys and per-device-pair sequence numbers are unchanged.
4. Online_Sync routes to the recipient device as before. Offline chat.sync.envelope and chat.envelopes.ack operate only on the current recipient device's inbox, including envelopes from its own account. Never broaden these operations to all devices owned by the user.
5. For send/sync/ACK, the supplied sender_device_id/device_id must match the authenticated WebSocket session device. Mismatch returns success=false and error.code=session_device_mismatch with the operation's result type. Missing/malformed device fields return invalid_request. An A1 connection cannot read or ACK A2's inbox.
6. iOS uses is_own_device to select the local own-device synchronization UI/semantics, not to relax cryptographic validation. Prevent sync loops. This does not automatically migrate old message history to new devices. Revoked/pending devices remain ineligible.

Some HTTP checks have now been exercised, as recorded below. Live two-device WebSocket, message delivery and cryptographic acceptance remain outstanding. See the [isolated tests and acceptance checklist](../tests/message_storage_isolated/README.md).

### 20.1 Device HTTP test record (2026-10-16)

Evidence: user-supplied Windows PowerShell output from [user_devices_test.ps1](../tests/user_devices_test.ps1), targeting `http://localhost:8082`, with successful Alice login. Result: **PASS=87, FAIL=0, SKIP=3**. These are assertion counts, not HTTP request counts. This is not an agent rerun or evidence that the isolated C++ tests/full build passed.

Verified:

- Default own-account query, explicit target_user_id, legacy /friend_devices with friend_id, and matching target aliases returned 200.
- Each query returned four devices. Assertions checked owner, active status, unique UUIDs, top-level/item is_own_device=true, public-key hex format and nonempty protocol name.
- Conflicting aliases: 400 conflicting_target_user_id.
- Malformed/nil UUID and numeric target: 400 invalid_target_user_id.
- Random unknown target: 403 not_friends. Legacy route without target: 400 invalid_friend_id. Missing token: 401.

| Skipped case | Reason / next step |
|---|---|
| Friend devices | FriendUserId was omitted; supply an existing friend and verify is_own_device=false |
| Own-device bundle | The first selected device returned key_bundle_unavailable; prepare a current unexpired bundle. This neither diagnoses the exact failed query condition nor says that all other devices lack bundles |
| WebSocket session binding | SessionDeviceId was omitted; supply an actual active Alice device and test rejection of mismatched send/sync/ACK identities |

Run the file in Windows PowerShell, rather than pasting its parameter and try/catch/finally blocks separately:

```powershell
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "D:\projects\cpp_backend_server\tests\user_devices_test.ps1" -BaseUrl "http://localhost:8082"
```

To include friend and WebSocket checks:

```powershell
powershell.exe -NoProfile -ExecutionPolicy Bypass `
  -File "D:\projects\cpp_backend_server\tests\user_devices_test.ps1" `
  -BaseUrl "http://localhost:8082" `
  -FriendUserId "0776df58-9cbe-4f81-b613-4439f6c3b566" `
  -SessionDeviceId "REPLACE_WITH_ALICE_ACTIVE_DEVICE_UUID"
```

The Bob UUID must exist and already be Alice's friend in the test database. Enter the password interactively; do not log tokens.

Limits: active status in returned rows alone does not verify filtering against pending/revoked fixtures. Key authenticity, prekey claims, successful delivery, Online_Sync, offline sync, persisted ACKs, duplicate delivery and revoke races still require independent acceptance. The script does not register/revoke devices, consume prekeys or insert messages, and does not verify end-to-end encryption.

## 21. Complete login: tickets, device verification and retries

### 21.1 Credential types and ordering

| Credential | Issuer | Purpose | Lifetime |
|---|---|---|---|
| login_ticket | POST /login_by_email | One existing-device verification OR new-device registration | 5 minutes, single use |
| access_token | POST /device_verification or /register_device; later refreshed | Protected HTTP and WebSocket authentication | Currently15 minutes |
| refresh_token | Device login completion | GET /refresh_token for a new Access Token | Currently7 days, device-bound; refresh does not extend |

New account: register account→password login→register device→save tokens/device ID. Existing device: password login→verify device→save new tokens. Supply ticket only in completion JSON, not URLs or normal Bearer authentication. Knowing user_id/device_id is not authentication.

### 21.2 POST `/device_verification`

Public route with mandatory ticket authentication. The former GET route is not registered. Request:

```json
{
  "login_ticket": "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef",
  "device_id": "f7ab7d41-9955-4a73-922d-7b7a80ebdac4"
}
```

The ticket example is a format placeholder. device_id must be a canonical36-character non-nil UUID string; missing/non-string/malformed/nil values return400 invalid_device_id. Server derives user_id from the ticket, ignoring body.user_id, then verifies ownership and device/account state. Success200:

```json
{
  "id": "7a29cba5-cfd4-41c2-b805-2f9782d5dffc",
  "device_id": "f7ab7d41-9955-4a73-922d-7b7a80ebdac4",
  "device_status": "active",
  "access_token": "ACCESS_TOKEN",
  "refresh_token": "REFRESH_TOKEN"
}
```

New-device registration returns the same fields with201. No separate GenerateTokenPairs call or password fields are used here.

### 21.3 Completion errors

```json
{"error":{"code":"invalid_login_ticket","message":"Login ticket is invalid, expired or already used"}}
```

| HTTP | code | Scope/action |
|---|---|---|
| 400 | missing_request_body / invalid_json | Both completion routes |
| 401 | invalid_login_ticket | Missing/malformed/unknown/expired/replayed; fresh password login after expiry/use |
| 403 | account_disabled | Ticket account unavailable |
| 400 | invalid_device_id | Verification UUID invalid |
| 404 | device_not_found | Verification: missing device; registration remains possible with a still-valid ticket |
| 403 | device_not_owned | Device belongs to another user; body.user_id cannot override |
| 403 | device_not_active | Device inactive; revoked devices are not reactivated |
| 503 | database_unavailable | Verification: connection/08 SQLSTATE; registration: Connection kind; commit may be uncertain |
| 503 | retry_later | Verification only:40001/40P01; retry same ticket |
| 500 | verification_device_failed | Other verification failure |
| 500 | register_device_failed | Other registration failure; Section13's400 validation still applies |

Mappings differ by Handler; branch on status/code, not exact message. Multiple invalid fields expose only the first detected error.

### 21.4 Transactions, concurrency and lost responses

Ticket is256 random bits; PostgreSQL stores only a BLAKE2b hash with login-ticket-v1 purpose prefix. LoginTicketRepository locks the ticket FOR UPDATE, derives trusted user, locks/checks active account/device, rechecks wall-clock expiry after locks, consumes the ticket, and inserts device/bundle if needed plus a device-bound Refresh Token. RefreshTokenRepository::insertRefreshToken receives that same DatabaseConnection and never leases/commits separately. DB failure rolls back all writes.

Validation normally leaves the ticket unused. Concurrent completion succeeds at most once; expired records cannot authenticate before cleanup. Success means commit, not client-side credential persistence.

If a committed response is lost, replay returns401; a connection error may leave commit outcome uncertain. Obtain a fresh ticket via password login. Existing devices can verify the same device_id. Registration uses a server-generated UUID and has no response-recovery/idempotency endpoint: repeating with another ticket may create another device, so do not retry blindly. Access-token signing occurs after commit; signing failure also requires fresh login. Neither500 nor timeout proves rollback.

### 21.5 iOS ordering

1. Password success yields only a short-lived ticket, not permission to connect WebSocket/upload prekeys.
2. With a stored device_id, POST verification. Without one, locally generate/persist real keys and POST registration.
3. Durably save final tokens and device_id. Use access_token for normal APIs and refresh_token for refresh.
4. Upgrade WebSocket with Authorization and deviceID headers; business JSON still requires device fields and a valid token. Tickets play no role afterward.
5. Revocation revokes device refresh credentials and closes its connections; previously issued JWTs do not instantly become globally invalid.

Registration currently checks key encoding/length, not cryptographic signature validity. Random test materials cannot support real encryption. A ticket proves recent password validation, not email or device-private-key ownership. Use TLS and never log plaintext credentials.

[Deployment and login500 diagnostics](#22-deployment-migration-privileges-and-login500-diagnostics)

## 22. Deployment, migration, privileges and login500 diagnostics

### 22.1 Database prerequisites

Apply [002_login_tickets.sql](../database/migrations/002_login_tickets.sql) to every database actually used by the backend. Existing users/user_devices/device_key_bundles/refresh_tokens tables are prerequisites. Migration ensures:

| Object | Rule |
|---|---|
| app.login_tickets.ticket_hash | TEXT primary key,64 lowercase hex characters; hash, not plaintext ticket |
| user_id | Non-null UUID FK to app.users(id) |
| created_at / expires_at | Non-null TIMESTAMPTZ, expiry after creation |
| consumed_at | Nullable TIMESTAMPTZ, non-null means consumed |
| login_tickets_expiry_idx | Maintenance index on expires_at |
| refresh_tokens.device_id | Non-null UUID; composite device_id/user_id FK to the same owned device |
| refresh_tokens_validate_device | Validates active device on insertion/binding updates; later status changes still need refresh checks/revocation |

Migration is transactional and never deletes credentials. Legacy null-device rows abort/roll back migration. Marking them revoked does not satisfy NOT NULL; an administrator must explicitly remove/migrate them using trustworthy ownership data, not random device UUIDs.

### 22.2 Ubuntu/WSL superuser commands

psql is the client command; the usual database superuser is postgres, not psql. This example uses backend_dev: match DATABASE_URL and apply separately per environment.

```bash
cd /mnt/d/projects/cpp_backend_server
sudo -u postgres psql -d backend_dev -v ON_ERROR_STOP=1 < database/migrations/002_login_tickets.sql
```

Without-h this uses the local Unix socket; authentication depends on pg_hba.conf. Grant the actual runtime role, e.g. only if the backend uses back_dev_app:

```bash
sudo -u postgres psql -d backend_dev -v ON_ERROR_STOP=1 -c 'GRANT USAGE ON SCHEMA app TO back_dev_app; GRANT SELECT, INSERT, UPDATE ON app.login_tickets TO back_dev_app;'
```

Substitute backend_manager/another role if appropriate; granting only the GUI administrator is insufficient. Preserve existing device/key/refresh privileges. No new environment variables: DATABASE_URL and JWT_SECRET remain required. Migrate/grant first, then build/deploy and update clients. Local examples use8081; the deployed service may differ. See [deployment notes](login-ticket-deployment.md).

### 22.3 Request errors versus internal failures

| Symptom | Meaning/action |
|---|---|
| PowerShell invalid URI/hostname | No request sent; baseUrl must be plain http://localhost:8081 |
| 404 route_not_found | Wrong method/path, different or stale binary |
| Registration409 then login401 invalid_credentials | Conflict does not establish the expected account credentials |
| Login500 with top-level code=internal_error | Login Handler executed; check ticket schema/permissions/database and other exceptions; registration has not run |
| Completion401 invalid_login_ticket | Malformed/expired/used ticket; obtain a fresh ticket, not a different user_id |
| Completion500/timeout | Commit may be uncertain; use Section21.4 recovery, not blind replay |

Run read-only checks in the backend database as its runtime role:

```sql
SELECT current_database(), current_user;
SELECT to_regclass('app.login_tickets') AS ticket_table;
SELECT
    has_table_privilege(current_user, to_regclass('app.login_tickets'), 'SELECT') AS can_select,
    has_table_privilege(current_user, to_regclass('app.login_tickets'), 'INSERT') AS can_insert,
    has_table_privilege(current_user, to_regclass('app.login_tickets'), 'UPDATE') AS can_update;
```

NULL ticket_table indicates no visible relation at that name; false privileges require grants. Superuser results do not establish application-role access. Common SQLSTATEs:42P01 missing relation,42501 insufficient privilege (including locking queries),42703 missing column. The generic client code cannot distinguish them.

```bash
sudo journalctl -u cpp-backend-test.service -n 80 --no-pager
```

The current login Handler hides exception details without logging SQLSTATE, so journal output may be insufficient. Add only stage/error-code diagnostics, never passwords/tickets/tokens or credential-bearing DATABASE_URL. A client500 alone is not proof of a particular database fault.

### 22.4 Validation and maintenance scope

login_ticket_isolated_test covers expiry/concurrent single use/rollback with simulated dependencies. tests/login_ticket_http_test.py is opt-in live HTTP acceptance against a migrated test service. Missing test environment skips that script, not a live DB pass. This documentation task did not migrate/grant/deploy the target service.

Cleanup is not automatically scheduled; expire/delete rows under your retention policy. Expired rows remain invalid before cleanup. No API exposes ticket_hash or renews/replays tickets to recover final tokens.

## 23. Upload or replace the current avatar

`POST /upload_avatar` requires `Authorization: Bearer <access_token>`. Obtain a `login_ticket` from `/login_by_email`, then complete login through `/device_verification` or `/register_device` to obtain an Access Token.

| Request item | Requirement |
| --- | --- |
| `Content-Type` | `image/jpeg` |
| Body | Raw JPEG bytes. Width and height must each be `512` pixels. The body must contain `1` to `262144` bytes |
| `Content-Length` | The exact JPEG byte count. `curl.exe --data-binary` sets this automatically |
| `Content-Encoding` | Omit it or use `identity` |

Crop, resize, and encode the image as JPEG on the client before sending the file bytes. The server uses TurboJPEG to check format, dimensions, and full decoding, then saves the supplied JPEG synchronously. The authenticated identity determines ownership. The server returns `200 OK` after publishing the file and committing the database binding. Each replacement creates a new avatar ID and revokes the previous avatar.

In Windows PowerShell, use the `$accessToken` obtained after completing device login in the same session. Set `$avatarPath` to the full path of your local test image.

```powershell
$baseUrl = 'http://127.0.0.1:8081'
$avatarPath = 'C:\path\to\avatar-512.jpg'
curl.exe -i --request POST "$baseUrl/upload_avatar" `
    --header "Authorization: Bearer $accessToken" `
    --header 'Content-Type: image/jpeg' `
    --data-binary "@$avatarPath"
```

The success response uses `application/json`.

```json
{"avatar":{"id":"a7c2d8e1-4f56-47b9-8a31-2d6e390bc123","size_bytes":18675}}
```

| HTTP status | `error.code` | Condition |
| --- | --- | --- |
| 400 | `invalid_http_request` | Malformed headers or body framing, including duplicate critical headers or `Transfer-Encoding` |
| 400 | `missing_request_body` | Empty body |
| 400 | `invalid_avatar_jpeg` | JPEG header parsing or image decoding failed |
| 401 | `invalid_access_token` / `access_token_expired` | Missing, invalid, or expired Access Token |
| 403 | `avatar_user_unavailable` | Account is missing or inactive |
| 413 | `avatar_too_large` | Body exceeds 256 KiB |
| 415 | `unsupported_avatar_content_type` | Missing or mismatched `image/jpeg` media type |
| 415 | `unsupported_avatar_content_encoding` | HTTP content encoding other than `identity` |
| 422 | `invalid_avatar_dimensions` | JPEG width or height differs from 512 |
| 500 | `avatar_storage_failed` | File write, sync, or publication failed |
| 500 | `avatar_save_failed` | Database save failed |
| 503 | `avatar_decoder_unavailable` | JPEG decoder initialization failed |
| 503 | `database_unavailable` | Database connection error. The save outcome may need verification |

### 23.1 Test environment checks

Before deployment, verify that `app.avatars` and `app.user_avatars` exist and that the backend database role has the required grants. The test unit is `cpp-backend-test.service`. It loads `FILE_STORAGE_ROOT=/home/developer/.local/share/cpp-backend-test/files` from `/etc/cpp-backend-test-storage.env`. The root must exist and the service account must be able to traverse it and write to the staging and final avatar directories. The server publishes JPEGs under `objects/avatars/<first two UUID characters>/<next two UUID characters>/<UUID>.jpg`.

Restart `cpp-backend-test.service` after replacing the deployed binary. Use `cmp` to compare the new build with `/proc/<PID>/exe` for the unit's `MainPID`. A `404 route_not_found` response at `/` confirms HTTP reachability. Test avatar upload separately with the authenticated request above.

```bash
sudo journalctl -u cpp-backend-test.service -n 50 --no-pager
```

For `avatar_storage_failed`, check the service log's `code` and `reason` fields.

## 24. Download an avatar

`POST /get_avatar` requires `Authorization: Bearer <access_token>`. Send `Content-Type: application/json` and an `avatar_id` string in the request body. Use the `avatar_id` from the friends list or `avatar.id` from your own successful upload.

```json
{"avatar_id":"a7c2d8e1-4f56-47b9-8a31-2d6e390bc123"}
```

The server identifies the requester from the token. Only the owner or a current friend can download an active, unrevoked avatar currently bound to an active account. A missing, replaced, revoked, or inaccessible avatar returns `404 avatar_not_found`.

Success returns `200 OK` with `Content-Type: image/jpeg` and `Content-Length` set to the response size in bytes. The body contains the raw JPEG bytes. Error responses use JSON.

In a Windows PowerShell session with a valid `$accessToken`, replace `$avatarId` with a UUID returned by the API.

```powershell
$baseUrl = 'http://localhost:8082'
$avatarId = 'a7c2d8e1-4f56-47b9-8a31-2d6e390bc123'
$body = @{ avatar_id = $avatarId } | ConvertTo-Json -Compress
Invoke-WebRequest -UseBasicParsing -Method Post -Uri "$baseUrl/get_avatar" `
    -Headers @{ Authorization = "Bearer $accessToken" } `
    -ContentType 'application/json' -Body $body `
    -OutFile (Join-Path $env:TEMP 'downloaded-avatar.jpg')
```

| HTTP | code | Condition |
| --- | --- | --- |
| 400 | `missing_request_body` | Request body is empty |
| 400 | `invalid_json` | Request body cannot be parsed as a JSON object |
| 400 | `invalid_avatar_id` | Missing `avatar_id`, wrong type, or invalid UUID format |
| 401 | `invalid_access_token` / `access_token_expired` | Authentication failed or the token expired |
| 404 | `avatar_not_found` | Avatar is unavailable or the requester lacks access |
| 500 | `avatar_fetch_failed` | Database query failed |
| 500 | `avatar_read_failed` | File could not be opened, reading failed, or the file is empty |
| 503 | `database_unavailable` | Database connection error |

## 25. WebSocket avatar upload and friend synchronization

### 25.1 Upload

After opening a WebSocket bound to an active device, send a JSON text message. The server validates the Bearer token, the account and device bound to the connection, and the supplied `device_id`.

```json
{
  "type": "user.upload_avatar",
  "authorization": "Bearer <access_token>",
  "device_id": "<current WebSocket device UUID>",
  "jpeg_base64": "<JPEG encoded as standard Base64>"
}
```

Use standard Base64 with `=` padding where needed. Send the encoded string without a `data:image/jpeg;base64,` prefix or line breaks. The decoded data must be a complete 512×512 JPEG of at most 256 KiB. WebSocket and [HTTP upload](#23-upload-or-replace-the-current-avatar) share validation, storage, and replacement logic.

```json
{
  "type": "user.upload_avatar.result",
  "success": true,
  "avatar": {
    "id": "a7c2d8e1-4f56-47b9-8a31-2d6e390bc123",
    "size_bytes": 18675
  }
}
```

Upload errors use the same result type with `success: false` and `error.code`. Codes include `invalid_avatar_base64`, `avatar_too_large`, `invalid_request` for a missing or malformed device UUID, `session_device_mismatch` for a different device, and `server_busy` when the task could not be queued. See Section 23 for image validation and storage errors. Clients must also handle `type: "error"` for common authentication and session binding failures.

### 25.2 Online delivery and reconnect

When Alice replaces her avatar over HTTP or WebSocket, the server queues an event for her current friends' connected devices after the database commit succeeds.

```json
{
  "type": "user.avatar_changed",
  "user_id": "<Alice's user UUID>",
  "avatar_id": "a7c2d8e1-4f56-47b9-8a31-2d6e390bc123"
}
```

The event carries identifiers only. Online clients can coalesce events and refresh the friend list to confirm the current avatar ID, preventing a late event from reverting the display after concurrent uploads. Event delivery is best effort. The reconnect flow recovers missed updates.

**After each successful WebSocket reconnect, B's iOS app must call `GET /fetch_friends` and compare the server and local `avatar_id` values by friend `id`.**

| Comparison | iOS behavior |
| --- | --- |
| Same ID | Reuse the cached image for that ID. Download on demand if the image is absent and needed. |
| Changed to another UUID | Update the desired ID. Check the cache and call `POST /get_avatar` on a miss when the image is needed. Keep the previous image visible until the replacement is decoded, then update the avatar view. |
| Server returns `null` | Clear the friend's current avatar binding and show the default image. |

Key image caches by `avatar_id` and bind views by friend `id`. When a download finishes, update the view only if its requested ID still matches the friend's desired ID. If the download returns `404 avatar_not_found`, refresh the friends list and use its current ID.

## 26. Request a chat attachment upload permit over WebSocket

Send a JSON text message over a WebSocket bound to an active device. The server takes the account and device from the authenticated session.

```json
{
  "type": "file.upload.request",
  "authorization": "Bearer <access_token>",
  "request_id": "4ae3f215-7c68-49b9-9e1f-c19f9446a107",
  "size_bytes": 182430
}
```

- `file.upload.permission` is a compatibility alias. Both request types return `file.upload.request.result`.
- `request_id` is a non-nil UUID generated by the client. Reuse it for retries of the same request on the same device.
- `size_bytes` is the ciphertext size. It must be a positive integer within PostgreSQL's `BIGINT` range.
- `sha256_hex` is optional. If supplied, use the ciphertext's SHA-256 digest as 64 hexadecimal characters.

### 26.1 Initial success and retry

```json
{
  "type": "file.upload.request.result",
  "request_id": "4ae3f215-7c68-49b9-9e1f-c19f9446a107",
  "success": true,
  "attachment_id": "09ecaabc-31b3-4167-b65c-d3747e268200",
  "upload_id": "712f090e-025a-488c-a0d7-813716afc4aa",
  "upload_state": "authorized",
  "expires_at": "2026-11-11T22:10:00.000000Z",
  "upload_url": "/upload_file",
  "upload_token": "<short-lived upload credential>",
  "credential_version": 1,
  "method": "PUT",
  "required_headers": {"Content-Type": "application/octet-stream"}
}
```

The server creates the attachment and upload task in one transaction. The initial permit lasts 10 minutes, and the database stores the credential hash. A retry from the same device with the same request ID, size, and digest returns the existing attachment ID, upload ID, state, and deadline. It omits the upload credential and URL, and includes `requires_renew: true` when the task is still authorized and unexpired. Changing the size or digest for the same request ID returns a conflict.

The `requires_renew` flag identifies a task eligible for renewal. Renewal, status, cancellation, and publication remain in the [attachment protocol draft](file-storage/attachment-protocol.md).

### 26.2 Error responses

A failed permit request returns `file.upload.request.result`, `success: false`, and `error: {code, message}`. The server echoes `request_id` when it has parsed a valid ID. Clients should also handle `type: "error"` from shared token and session checks.

| `error.code` | Condition |
| --- | --- |
| `invalid_request` | Invalid request ID, size, or digest |
| `upload_permission_denied` | The transaction found an inactive account or device, or a device ownership mismatch |
| `upload_request_conflict` | The same device and request ID were used with a different size or digest |
| `server_busy` | The service task could not be queued |
| `database_unavailable` / `retry_later` | Database connection failure or retryable transaction conflict. Retry with the original request ID. |
| `upload_permission_failed` / `internal_server_error` | Another database error or an unexpected failure while creating the permit |

### 26.3 HTTP upload endpoint and permit verification

Resolve the permit response's `upload_url` against the HTTPS API base URL. The current relative path is `/upload_file`. Send a `PUT` request with these headers.

| Request header | Value |
| --- | --- |
| `Authorization` | `Bearer <access_token>` |
| `X-Upload-ID` | The non-nil `upload_id` UUID from the permit response |
| `X-Upload-Token` | The original 64-character hexadecimal `upload_token` from the permit response |
| `Content-Type` | `application/octet-stream` |
| `Content-Length` | Ciphertext size in bytes, matching the requested `size_bytes` |

The body contains raw ciphertext bytes. The parser requires an explicit `Content-Length` and rejects `Transfer-Encoding`, `Expect`, and duplicate headers. The Reactor gets the account identity from the Access Token. A background task checks upload ownership, credential hash, expiry, task and attachment state, account and bound device status, and declared length.

| HTTP | Example `error.code` | Condition |
| --- | --- | --- |
| 400 | `missing_upload_id` / `invalid_upload_id` / `missing_upload_token` / `invalid_upload_token_format` / `upload_content_length_mismatch` | Missing credentials, invalid format, or length differs from the permit |
| 401 | `invalid_access_token` / `access_token_expired` | Access Token is invalid or expired |
| 403 | `upload_permission_denied` | Permit is unavailable or the identity or credential does not match |
| 405 | `upload_method_not_allowed` | Request uses a method other than `PUT` |
| 411 / 415 | `missing_upload_content_length` / `invalid_upload_content_type` | Missing length or unsupported media type |
| 500 / 503 | `upload_verification_failed` / `upload_verification_unavailable` | Verification threw an exception or could not be queued |

The server returns HTTP `200 OK` after the database commit. The response identifies an attachment ready for a chat envelope. A digest mismatch returns `400 upload_digest_mismatch`. An incomplete body returns `400 incomplete_upload_body` on EOF or `408 upload_body_timeout` on idle timeout. Publication or completion failure returns `500 upload_finalization_failed`.

```json
{
  "success": true,
  "code": "upload_completed",
  "upload_id": "712f090e-025a-488c-a0d7-813816afc4aa",
  "attachment_id": "09ecaabc-31b3-4167-b65c-d3747e268200",
  "size_bytes": 182430,
  "upload_state": "completed",
  "attachment_state": "ready"
}
```

### 26.4 Nginx proxying and connectivity checks

The backend starts the upload listener at `127.0.0.1:8084`. Add this exact path match to the existing HTTPS `server` block alongside `location /`. The `20m` proxy limit is an example.

```nginx
location = /upload_file {
    client_max_body_size 20m;
    proxy_pass http://127.0.0.1:8084;
    proxy_http_version 1.1;
    proxy_request_buffering off;
    proxy_set_header Host $host;
    proxy_set_header Connection close;
}
```

```bash
sudo nginx -t && sudo systemctl reload nginx
sudo ss -ltnp 'sport = :8084'
curl --noproxy '*' -i --max-time 5 http://127.0.0.1:8084/upload_file
curl -i --max-time 5 https://aittelegramapi.uk/upload_file
```

A `405 upload_method_not_allowed` response from both GET probes confirms that the direct and proxied requests reached the upload Reactor.

### 26.5 Sending an attachment from iOS

1. **Create a ciphertext file.** Use the file key and authenticated encryption defined by the attachment protocol. Save the ciphertext to a local file that can be read again. Set `size_bytes` to the ciphertext length and, if supplied, calculate `sha256_hex` over the same bytes. Keep the file and `request_id` for retries.
2. **Request a permit.** Send `file.upload.request` from the active device's WebSocket and correlate the result by `request_id`. Save the initial `upload_id`, `attachment_id`, `upload_token`, and `expires_at`. Keep the upload credential out of logs.
3. **Upload the ciphertext.** Resolve `upload_url` against the HTTPS API base URL. Use a file-backed request such as `URLSession.uploadTask(with:fromFile:)` with `PUT` and the headers in Section 26.3. The local ciphertext file determines the body length. Client upload progress measures transmission progress.
4. **Confirm publication.** After HTTP `200`, check `code == "upload_completed"`, `upload_state == "completed"`, and `attachment_state == "ready"`. Match both UUIDs and the byte count to the upload. The Reactor starts final verification as soon as all Content-Length bytes have been received and written successfully. The approximately 30-second idle timeout applies only while the request body is incomplete.
5. **Send the message envelope.** Put the attachment ID, original filename, file type, file key, and decryption parameters in the message plaintext. Use the existing per-device session to authenticate and encrypt a separate `packet_base64` for each target device. Upload the file ciphertext once. Use the existing `chat.newTextMessage` route with attachment metadata inside the encrypted packet for each target.

```json
{
  "type": "chat.newTextMessage",
  "authorization": "Bearer <access_token>",
  "message_id": "<logical_message_uuid>",
  "sender_device_id": "<current_device_uuid>",
  "recipient_device_id": "<recipient_device_uuid>",
  "protocol_version": "<existing_envelope_protocol_version>",
  "packet_base64": "<recipient-specific encrypted envelope>",
  "attachment_ids": []
}
```

Use one stable message_id per logical message. Reuse the original encrypted packet and protocol version when retrying to the same device. Encrypt the attachment description inside the packet; omit the outer attachment_ids or send an empty array. Envelope delivery validates devices and friendship and stores the opaque packet. Sending an envelope currently leaves attachment retention dates unchanged. Upload completion sets unreferenced_expires_at to one day after completion. Downloads check both that date and any expires_at value. Upload permit expiry is a separate deadline.

### 26.6 Receiving attachments and recovering from failures

- Read online envelopes from `Online_Sync.envelope`. Use `chat.sync.envelope` to catch up after reconnecting. Both paths return `packet_base64` and `created_at`. Clients decrypt the attachment metadata. The compatibility `attachment_ids` field is always an empty array. Use the existing ACK after the envelope has been stored reliably.
- Authenticate and decrypt packet_base64, obtain the attachment description, and download ciphertext as described in Section 26.7. ACK after reliable envelope persistence; track attachment download separately. Use the same attachment processing for online delivery and offline synchronization.
- If the upload response is lost or times out, resend `file.upload.request` with the original request ID, size, and optional digest. An existing `completed` task lets the client proceed with its original attachment ID. If it is still `receiving`, wait and query again before attempting another upload. Use a new request ID after failure or expiry. If the original token was lost while the task is still `authorized`, request a new permit with a new request ID because renewal is pending.
- Envelopes store the encrypted packet. Attachment metadata is decrypted by clients. The outer attachment_ids field is retained as an empty compatibility array.

### 26.7 Download attachment ciphertext from iOS

#### 26.7.1 Endpoint and request

Use GET https://aittelegramapi.uk/download_file in production. The download Reactor listens on 127.0.0.1:8085 behind Nginx. Mobile clients use the reachable API domain; localhost on a phone refers to the phone.

Each request downloads one complete ciphertext file and has no body. Success is HTTP 200.

| Header | Required | Meaning |
|---|---|---|
| Authorization | Yes | Bearer followed by the current access_token |
| deviceID | Yes | Current active device UUID used by the authenticated user |
| X-Attachment-ID | Yes | Attachment UUID obtained from the authenticated, decrypted envelope |
| X-Uploader-ID | Yes | Original uploader user UUID from authenticated metadata or sender information; matches stored uploader_id |
| Accept | No | application/octet-stream |

All UUIDs must be valid and non-nil. Legacy attachment_id / uploader_id headers are accepted, but prefer the X- headers through proxies. Send one naming convention.

~~~http
GET /download_file HTTP/1.1
Host: aittelegramapi.uk
Authorization: Bearer <access_token>
deviceID: <current_device_uuid>
X-Attachment-ID: <attachment_uuid>
X-Uploader-ID: <uploader_user_uuid>
Accept: application/octet-stream

~~~

deviceID identifies the downloading device. X-Uploader-ID identifies the original uploader. File keys, nonces, original filenames and local storage paths are managed by the client.

#### 26.7.2 Envelope metadata

For Online_Sync.envelope or chat.sync.envelope, authenticate and decrypt packet_base64 first. The attachment description is part of the client encrypted-message protocol; the server stores the opaque packet.

The description must supply the attachment ID, uploader user ID, ciphertext length, file key, encryption format and parameters, original filename and media type. Include ciphertext SHA-256 when available to compare against the uploaded ciphertext. Follow the existing client encryption and encoding format.

The outer attachment_ids field is retained for compatibility and is always empty in responses. Obtain attachment metadata from the authenticated decrypted packet. Associate logical message and attachment IDs locally to avoid duplicate downloads from online delivery and offline sync.

#### 26.7.3 Server validation and access

The server validates the access token, then checks the database in a DiskPool task. The account must be active, and deviceID must belong to that account and be active. Attachment and uploader IDs must match. The attachment must be ready, undeleted, and within both expires_at and unreferenced_expires_at deadlines when set.

Recipient relationships are inside the encrypted packet. An active device of an active authenticated account holding the correct attachment and uploader IDs can download the ciphertext. The file key and authenticated decryption determine content readability. Device status is checked when starting the download; an already started download does not recheck revocation per block.

After opening the file, fstat checks that it is a regular file with the stored size_bytes. Content-Length uses that database size.

#### 26.7.4 iOS workflow

1. Authenticate and decrypt the envelope and validate the attachment description. Persist it reliably, then ACK through the existing mechanism. Track message persistence and attachment download completion separately.
2. Construct a bodyless GET with current credentials, deviceID and both attachment identifiers. Use a file-backed download, such as a URLSession download task, to an app-managed temporary location to bound memory consumption.
3. Check HTTP status before processing the file. Only HTTP 200 enters the success path. Errors normally contain JSON, but proxies can return HTML; handle the status even when error decoding fails.
4. Show progress using received bytes and Content-Length. Mark completion only after the network task succeeds and validation finishes.
5. Compare temporary-file size, response Content-Length and the encrypted description's ciphertext size. If supplied, compare SHA-256 over the downloaded ciphertext. Discard incomplete or mismatching output and retry the complete download.
6. Authenticate and decrypt using the file key and parameters from the envelope. Publish plaintext to the cache, thumbnail generator or preview only after authentication succeeds. Discard unusable output on failure.
7. Associate cache entries with attachment_id. Display the decrypted original filename, normalize it before local filesystem use, and use app-generated IDs for physical filenames when appropriate.
8. The client makes one request. HTTP handles continuous reception; clients do not request individual internal 8192-byte server blocks.

Coalesce concurrent requests for the same attachment and reuse verified cached files. Range, 206 responses, ETag and resumable download are not implemented. Retries start a new full GET.

#### 26.7.5 Responses and recovery

~~~http
HTTP/1.1 200 OK
Connection: close
Content-Type: application/octet-stream
Content-Length: 42294

<42294 bytes of ciphertext>
~~~

The success body is raw ciphertext. It has no JSON wrapper or original filename. A read failure after headers have started closes the connection; detect the transport error or a file shorter than Content-Length.

An error before the success response uses this shape:

~~~json
{"error":{"code":"download_permission_denied"}}
~~~

| HTTP | error.code | Client action |
|---|---|---|
| 400 | missing_attachment_id / invalid_attachment_id | Check attachment metadata and request construction |
| 400 | missing_uploader_id / invalid_uploader_id | Check the original uploader UUID |
| 400 | missing_device_id / invalid_device_id | Check the current device UUID |
| 400 | unexpected_download_body | Send a GET without a body |
| 401 | access_token_expired / invalid_access_token | Use the existing refresh flow and retry with new credentials within a bounded policy; return to login if refresh fails |
| 403 | download_permission_denied | Account inactive, wrong device ownership or inactive device; stop automatic retries and synchronize device status |
| 404 | file_not_found | Attachment absent or attachment/uploader mismatch |
| 404 | route_not_found | Check URL and proxy routing |
| 405 | download_method_not_allowed | Use GET; response includes Allow: GET |
| 409 | file_not_ready | Upload incomplete or failed; inspect upload state and avoid infinite retries |
| 410 | file_expired / file_deleted | Mark the attachment unavailable while preserving the chat message |
| 500 | download_open_failed | Database lookup, file opening or size check failed; use bounded retry with backoff |
| 503 | download_disk_busy | Queue temporarily unavailable; use bounded retry with backoff |

Shared HTTP parsing errors may have additional codes. Attachment and uploader fields are checked before the token, and the device field is checked after authentication. Supply syntactically valid attachment and uploader IDs when testing 401. A database record whose disk file is missing currently produces 500 download_open_failed.

Keep the attachment description across retries and use the latest token. Handle 403, 404, 409 and 410 by their cause. For decryption authentication failures, verify the key and encryption format. Sending an envelope does not automatically extend the attachment deadline.

#### 26.7.6 Windows PowerShell check

Replace placeholders with actual credentials and attachment information. The output is ciphertext.

~~~powershell
$baseUrl = "https://aittelegramapi.uk"
$accessToken = "<access_token>"
$deviceId = "<current_device_uuid>"
$attachmentId = "<attachment_uuid>"
$uploaderId = "<uploader_user_uuid>"
$outputPath = Join-Path $env:TEMP "$attachmentId.bin"

curl.exe --silent --show-error --fail --connect-timeout 5 --max-time 120 --header "Authorization: Bearer $accessToken" --header "deviceID: $deviceId" --header "X-Attachment-ID: $attachmentId" --header "X-Uploader-ID: $uploaderId" --output "$outputPath" "$baseUrl/download_file"

if ($LASTEXITCODE -eq 0) {
    Get-Item -LiteralPath $outputPath | Select-Object FullName, Length
    Get-FileHash -LiteralPath $outputPath -Algorithm SHA256
} else {
    Write-Warning "Download failed; discard any partial output before retrying."
    Remove-Item -LiteralPath $outputPath -ErrorAction SilentlyContinue
}
~~~

Compare Length and SHA256 with the original ciphertext. Successful curl transfer is followed by client authenticated decryption.

#### 26.7.7 Proxy and deployment checks

Add this location to the existing HTTPS server block:

~~~nginx
location = /download_file {
    proxy_pass http://127.0.0.1:8085;
    proxy_http_version 1.1;
    proxy_buffering off;
    proxy_connect_timeout 5s;
    proxy_read_timeout 60s;
    send_timeout 60s;
    proxy_set_header Host $host;
    proxy_set_header Connection close;
}
~~~

~~~bash
sudo nginx -t && sudo systemctl reload nginx
sudo ss -ltnp 'sport = :8085'
curl --noproxy '*' -i --max-time 10 http://127.0.0.1:8085/download_file
curl -i --max-time 10 https://aittelegramapi.uk/download_file
~~~

These probes omit attachment fields and should return 400 missing_attachment_id. Deployment acceptance also requires an authenticated full download, ciphertext length and digest checks, and client decryption. Test expired tokens, inactive devices, wrong uploaders, expired attachments and interrupted downloads.

This section follows the current source. Linux compilation and real-device end-to-end acceptance remain to be confirmed in the deployment environment.
Apply database/migrations/005_registration_names.sql before deployment to allow hyphens in usernames. Display names count Unicode code points; a combined emoji can contain multiple code points. Case and symbols are preserved. Usernames exclude spaces and non-ASCII characters. Alice-01 is stored as alice-01 on registration. Existing usernames are preserved. The display-name constraint uses NOT VALID to retain historical values while enforcing the rule on subsequent writes.

## 27. APNs token binding

### 27.1 Endpoint and implementation scope

`POST /binding_apns_token`, with `Authorization: Bearer ACCESS_TOKEN` and `Content-Type: application/json`.

Handler parses the request, ApnsService computes the installation secret digest and coordinates the operation, and ApnsRepository verifies credentials and saves bindings in one transaction. The authenticated user UUID overrides any body.user_id. Apply `database/migrations/006_push_bindings.sql` as a database administrator before deployment; the existing app.installations table is required.

### 27.2 Request

```json
{
  "installation_id": "22222222-2222-4222-8222-222222222222",
  "secret": "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",
  "device_id": "33333333-3333-4333-8333-333333333333",
  "environment": "sandbox",
  "push_kind": "alert",
  "token": "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb"
}
```

All values are illustrative. Obtain installation_id and installation_secret from POST /register_installation; submit the latter under the field name **secret** here.

| Field | Type | Validation |
|---|---|---|
| installation_id | Required string | 36-character hyphenated, non-nil UUID |
| secret | Required string | Exactly 64 lowercase hexadecimal characters; preserved without trimming or case conversion |
| device_id | Required string | 36-character hyphenated, non-nil UUID; must belong to the authenticated user and be active |
| environment | Required string | Exactly `sandbox` or `production` |
| push_kind | Required string | Exactly `alert` or `voip` |
| token | Required string | Nonempty even-length hexadecimal text, at most 1024 characters; uppercase accepted and normalized to lowercase |

The body must be a JSON object and no larger than 16384 bytes. Token spaces, angle brackets and Base64 are rejected. Extra fields are ignored; binding_id, revision and idempotency fields are not currently parsed. Use a regular APNs token for alert and a PushKit token for voip. Format validation does not establish token ownership or its actual environment/channel.

### 27.3 Successful response

**Creation, updates and repeated registrations all return HTTP 200 after the database transaction commits.** Use created to distinguish insertion from update.

```json
{"installation_id":"22222222-2222-4222-8222-222222222222","binding_id":"44444444-4444-4444-8444-444444444444","device_id":"33333333-3333-4333-8333-333333333333","environment":"sandbox","push_kind":"alert","state":"active","revision":1,"updated_at":1796086800,"created":true,"changed":true,"redis_synced":false}
```

updated_at is Unix seconds. HTTP200 confirms a committed database operation, including when subsequent Redis synchronization fails. Neither secret nor token is echoed.

| Field | Client interpretation |
|---|---|
| created | New database channel row versus existing row |
| changed | Authorization data changed; false may still advance revision and timestamps |
| binding_id | Server-selected authorization ID; save it, do not generate it locally |
| revision | Server version; read-only, not a supported request parameter |
| redis_synced | true: affected binding Hashes synchronized and operation pause released; false: database committed, cache completion unconfirmed |

true is not an APNs delivery receipt or proof of a complete notification workflow; regular C++ alert sending is in testing (section27.11). On false, retain database success and mark cache synchronization pending; do not create another installation, undo login or retry indefinitely. Durable recovery is pending; use server investigation or bounded foreground resubmission of current data.

The key is (installation_id, environment, push_kind). Exact repetitions retain binding_id and return changed=false; each accepted registration still advances installation revision and refreshes last_seen_at and binding timestamps. Token replacement, ownership changes or reactivation generate a new binding_id. Switching accounts/devices disables other active channels owned by the previous account/device in the same installation; clients must register each required channel again.

### 27.4 Errors and limitations

| HTTP | error.code | Condition |
|---|---|---|
| 401 | invalid_access_token / access_token_expired | Router authentication failure |
| 400 | missing_request_body / invalid_json | Missing body or invalid JSON object |
| 413 | request_body_too_large | Body exceeds 16384 bytes |
| 400 | missing_FIELD / invalid_FIELD | Required field missing, wrong type or invalid format |
| 403 | invalid_installation_credentials | Unknown installation or wrong secret |
| 403 | installation_revoked | Installation revoked |
| 403 | device_unavailable | Device/account inactive or device not owned by authenticated user |
| 409 | push_token_conflict | Token active under another installation for this environment/channel |
| 409 | binding_conflict | Database uniqueness conflict |
| 503 | database_unavailable / retry_later | Connection failure or retryable transaction conflict |
| 400 | invalid_request | Service parameter validation failed |
| 500 | apns_binding_failed | Pre-commit failures, including pause acquisition; post-commit Redis errors instead return200 with redis_synced=false |

Handler responses use Cache-Control: no-store. Router authentication responses retain their existing headers. Denied credentials do not refresh last_seen_at. Transaction errors roll back binding, revision and last_seen changes together.

Implemented: installation-level pause, Lua operation-ID/revision checks and Hash writes, TTL, disabled-channel synchronization and owner-checked pause release. Active and disabled Hashes expire after300 seconds, refreshed on successful publication. Expiration removes cache only, not database bindings; clients must not register every300 seconds. A future reader must fall back to the database on a miss. Pause markers do not auto-expire.

Device Set indexes and regular alert sending now exist in testing (section27.11). Index-miss/expired-Hash database refill and continued sending are implemented. Pending: durable outbox/recovery, standalone unbinding, APNs invalidation feedback and complete production delivery guarantees. Redis pause failure before commit still prevents persistence. Request version/idempotency checks are pending: a late old-account request can change database ownership. Client serialization reduces risk but does not replace a server protocol. Current multi-key Lua targets standalone Redis; Cluster requires a consistent hash-slot key design first.

Verification uses simulated dependencies; full Linux compilation and live PostgreSQL/Redis/iPhone acceptance remain outstanding.

### 27.5 Ubuntu example

```bash
curl -i -X POST 'https://aittelegramapi.uk/binding_apns_token' \
  -H "Authorization: Bearer $ACCESS_TOKEN" \
  -H 'Content-Type: application/json' \
  --data-binary @binding-request.json
```

Use the request format above and protect the file containing credentials. Refresh the login token on authentication expiry. Do not treat redis_synced=false as confirmation that notification delivery is ready.

### 27.6 Client-managed identities and tokens

| Item | Source and lifecycle |
|---|---|
| installation_id + installation_secret | POST /register_installation; persist together in Keychain, retain across account switches. Not login credentials |
| Access/Refresh Tokens | Current account authentication; never reuse A credentials for B |
| device_id | Active business device registered/verified for the current account; A's ID cannot simply become B's |
| Regular APNs token | System registration callback; push_kind=alert |
| PushKit VoIP token | PushKit credentials callback; push_kind=voip |
| environment | Actual signed APNs environment: development maps to sandbox, production maps to production; unrelated to the backend deployment name |
| Binding response state | Track per current account/device/environment/channel; discard old-account local success markers on switching |

An Apple token is a delivery address, not an account identity. It may remain unchanged across account switches; B must still register it. Do not use it as a user, business-device or installation ID.

Register with Apple on each launch and obtain the current regular token from the system rather than treating a persisted token as authoritative. The current process may retain the latest callback value while waiting for login. Persist installation credentials securely; do not confuse them with Apple tokens. [Apple registration documentation](https://developer.apple.com/documentation/usernotifications/registering-your-app-with-apns)

Do not mix Bundle IDs, environments or alert/VoIP tokens. Inspect the actual signed aps-environment entitlement instead of relying only on DEBUG. [Apple environment entitlement](https://developer.apple.com/documentation/bundleresources/entitlements/aps-environment)

### 27.7 Apple callbacks and encoding

Regular notifications: call UIApplication.registerForRemoteNotifications and handle application(_:didRegisterForRemoteNotificationsWithDeviceToken:). Encode the Data bytes as lowercase hex:

```swift
let token = deviceToken.map { String(format: "%02x", $0) }.joined()
// Hand to the current-process binding coordinator with push_kind=alert.
```

Manage alert/sound/badge authorization via UNUserNotificationCenter. Receiving a token or successfully binding does not prove alert permission is granted.

VoIP: configure PKPushRegistry for .voIP; in pushRegistry(_:didUpdate:for:), encode pushCredentials.token the same way and submit push_kind=voip. On didInvalidatePushTokenFor, stop using the old channel token and mark invalidation pending; the server currently has no standalone invalidation/unbind endpoint. Never submit an empty or fabricated replacement. VoIP is for incoming calls, not regular chat alerts. [Apple PushKit documentation](https://developer.apple.com/documentation/pushkit/supporting-pushkit-notifications-in-your-app)

Do not use Data.description, angle brackets or Base64, or assume a fixed byte length. The endpoint permits at most1024 hex characters. Do not log real tokens, secrets or login credentials.

### 27.8 First launch, login and token refresh

1. If installation credentials are missing, obtain and securely persist the pair from POST /register_installation. Do not endlessly create installations after a timeout.
2. Register Apple channels and await current tokens. Before login, retain callback values only in the current process; do not call the protected binding endpoint.
3. Finish login and register_device/device_verification, obtaining the current account Access Token and active device_id. A login_ticket alone is insufficient.
4. When installation credentials, account/device authentication and a channel token are all available, call POST /binding_apns_token.
5. Submit alert and voip separately and serially for the installation, waiting for each response to avoid pause-marker contention.
6. On200, save database success; false redis_synced means pending cache confirmation.
7. Rebind current data on token callbacks, new login and launch after receiving system tokens. Unchanged token bytes do not eliminate the need to bind a new account. Access-token refresh or WebSocket reconnection does not require a new installation.

### 27.9 Switching the same iPhone from account A to B

1. Stop A's binding retries, queued requests and token-update submissions. Increment a local accountGeneration; ignore callbacks/responses belonging to earlier generations.
2. Where possible, let already submitted A binding requests finish before B proceeds. Cancelling a URLSession request does not guarantee the server stopped processing it.
3. End A's local session/WebSocket; remove account-specific local binding-success state and related displayed/pending notifications. Retain installation credentials. Reinstalling or changing installation IDs does not unbind A.
4. Authenticate B and register/verify B's business device. Use B's Access Token and device_id.
5. Submit the latest current-process alert token using B credentials even if the token equals A's.
6. After that response, register B's voip token if supported. Retain installation_id/secret, change the account/device authentication and channel-specific token/kind.
7. The first successful B binding updates its channel and disables other active old-account/device channels in the same installation. Registering alert does not automatically activate B's voip.
8. Accept only current-generation responses. A single serialized coordinator should use the current identity when dispatching token updates; never revive a queue carrying A credentials.

Example: initially alert=A and voip=A. B alert registration yields alert=B(active), voip=A(disabled). B voip registration then makes both channels B(active). If redis_synced=false, only the database phase is confirmed; old cache cleanup is not guaranteed.

### 27.10 Logout, lost credentials and failures

**No standalone unbind endpoint exists yet.** Clearing local credentials, closing WebSocket or stopping system registration does not disable the persisted binding. If A logs out without B taking over, A's binding may remain active. Do not promise server-side push revocation on local logout. Existing revoke_device is not integrated with this module's cache synchronization and is not a complete APNs unbind flow. Private-notification deployment needs server unbind/revocation and sender authorization checks.

| Situation | Client action |
|---|---|
| 200, redis_synced=true | Save database success; Hash synchronization is confirmed, delivery is not |
| 200, redis_synced=false | Retain success, mark pending; bounded foreground retry/server investigation, no infinite loop |
| 401 | Refresh only current-generation authentication; never refresh A to replay old requests after switching |
| 403 installation credentials/revoked | Stop retrying those credentials; recovery is required. New installation registration does not migrate/revoke old bindings |
| 403 device_unavailable | Correct current-account device registration/verification; do not invent device IDs |
| 409 push_token_conflict | Active token belongs to another installation; investigate old binding, do not repeatedly create installations |
| 500/503 | Completion unconfirmed; bounded backoff. A leftover pause may require server recovery |
| Timeout/disconnection | Database may have committed. Keep the installation and, if still the same account, resubmit current data with bounded retries |
| No Apple callback token | Await system registration; do not send empty tokens or an old account queue |
| Permission disabled/VoIP invalidation | Update local state; server-side active disable reporting is still pending |

Client serialization reduces races but does not provide strict account-switch isolation: request version checks, durable recovery and logout unbinding are still missing. Acceptance must cover separate channels, unchanged-token switching, token rotation, in-flight A requests, Redis failure returning200/false, logout without replacement, lost installation credentials and wrong environments. Test actual delivery separately.

### 27.11 Regular alert banner testing: iOS integration notice (2026-12-03)

**Regular APNs alert integration is now in the testing stage.** C++ sendApnsAlert(token, environment) sends the request, and pushApnsAlert(device_id) can resolve cached bindings and call it. main now injects an APNs callback into the WebSocket Dispatcher. On first successful chat.newTextMessage persistence, a separate service-pool task invokes pushApnsAlert(recipient device ID); the message result does not wait for Apple. Duplicates, denied messages and failed persistence do not trigger an alert. APNs/queue failures only log and cannot turn committed message success into failure. During testing, alert is attempted regardless of WebSocket online status. No new public HTTP test-send endpoint exists, and binding alone does not trigger a notification.

This round tests regular alerts, not PushKit VoIP/CallKit. POST /binding_apns_token is unchanged: after login/device verification, register a regular APNs token with push_kind=alert and the actual signed APNs environment. Do not use PushKit tokens or infer APNs environment from the backend deployment name.

Client preparation:

1. Enable Push Notifications for the correct Bundle ID and verify signing Team/aps-environment.
2. Request alert/sound/badge permission through UNUserNotificationCenter and inspect notificationSettings. Denied permission needs a Settings change; provisional permission may deliver quietly.
3. Register regular remote notifications, obtain current Data from didRegisterForRemoteNotificationsWithDeviceToken, encode hex and bind. Share only necessary test identifiers through appropriate channels; do not expose real tokens/secrets in public logs or chats.
4. HTTP200 confirms persistence. If redis_synced=false, investigate synchronization first: device-based sending first uses Redis; missing indexes or missing/invalid Hashes trigger database refill, followed by reread and shared validation. Refill rejected by a pause/version check does not bypass validation with a raw database result.
5. To show foreground banners, set UNUserNotificationCenter.current().delegate, retain the delegate in the app and implement the following callback (iOS14+).

```swift
func userNotificationCenter(
    _ center: UNUserNotificationCenter,
    willPresent notification: UNNotification,
    withCompletionHandler completionHandler: @escaping (UNNotificationPresentationOptions) -> Void
) {
    completionHandler([.banner, .list, .sound])
}
```

See [Apple foreground notification guidance](https://developer.apple.com/documentation/usernotifications/handling-notifications-and-notification-related-actions). Registration/binding does not imply permission to display alerts.

Localized payload (updated2026-12-04):

```json
{
  "aps": {
    "alert": {
      "title-loc-key": "APNS_NEW_MESSAGE_TITLE",
      "loc-key": "APNS_NEW_MESSAGE_BODY"
    },
    "sound": "default",
    "mutable-content": 1
  }
}
```

Headers: apns-push-type:alert, apns-topic:Bundle ID, apns-priority:10, apns-expiration:0. The binding environment selects sandbox/production; no automatic environment switching or retries. Payload contains no chat plaintext, message/envelope IDs, conversation route or badge count.

Test with the device online, first backgrounded/locked: after fresh alert binding, another account sends a new chat.newTextMessage to that device. Use a new logical message rather than replaying an existing message ID. Test both immediately after binding and after the300-second cache expires; database refill now supports continued sending, so periodic client rebinding is unnecessary. Then test foreground delegate presentation. Permission, Focus and notification-summary settings affect display. expiration=0 asks APNs not to store for later offline delivery; use envelope synchronization to recover messages independently.

apns_accepted means Apple returned HTTP200, not confirmed display. For apns_rejected inspect status/reason (BadDeviceToken, DeviceTokenNotForTopic, TopicDisallowed); for apns_transport_failed inspect network/HTTP2 support. Tapping this generic notification should open the app, validate the current account and run existing envelope synchronization, not create a decrypted chat item from the alert.

First-persistence new-message triggering is connected. Pending: durable retry/recovery, invalid-token disabling and full account-switch sending authorization. Use test accounts and generic alerts; this section is not a production delivery guarantee.

### 27.12 Client contract and full-review limitations (2026-12-03)

No HTTP endpoint or request/response field changed in this review. The normal path is connected: installation registration → authenticated binding → database transaction → Redis binding Hash/device Set → post-commit new-message task → HTTP/2 APNs alert.

| Situation | Current behavior and client action |
|---|---|
| Binding insert/update committed | HTTP200; retain created/changed/binding_id/revision. redis_synced confirms attempted affected Hash/index/pause processing, not delivery |
| First successful new-message persistence | Queue an alert attempt for recipient_device_id, regardless of WebSocket online status; message result does not wait for Apple |
| Duplicate message retry | Success/duplicate=true without another alert. Do not create another message ID merely to force notification retry |
| Cache expired after300 seconds | Query database, refill and reread through common validation; no periodic client rebinding needed |
| Apple rejects one binding | Log and continue other bindings for the same device; no automatic retry/invalidation |
| No visible banner | Inspect permissions, foreground delegate, Focus and server logs. Binding200/message success is not display confirmation |
| Notification tap | Generic payload has no message/conversation route; validate current login and synchronize/decrypt envelopes |
| Logout/switch/device revocation | Normal B takeover updates binding, disables old channels and maintains indexes. Standalone logout unbinding, revoke invalidation and strict race isolation remain incomplete |

Server-side limitations, not solvable by changing client request fields:

- Pause keys have no TTL and may remain after rollback/crash/cache failure; durable recovery is missing. Rebinding repeatedly is not a guaranteed repair.
- Hash/index writes and SADD/EXPIRE remain separate commands. Errors/concurrency may leave a partial index; a nonempty Set does not prove every binding is indexed.
- Cache hits do not recheck account/device revocation against the database. Pause checks and Apple transmission are not atomic. Account switching/logout may leave an old-notification window; revoke_device is not a complete push unbind operation.
- No durable push queue/retry. A crash after message commit but before alert enqueue can lose the reminder; recover actual messages through envelope synchronization.
- Each actual request occupies a service thread synchronously, with a10-second HTTP timeout. No dedicated push pool/connection-reuse strategy exists; high load competes with other business tasks.
- Environment is selected per binding, while topic uses the deployment-wide APNS_BUNDLE_ID. One deployment does not support registering tokens for arbitrary Bundle IDs.

Acceptance: first/repeated binding, token replacement, alert/voip switching, fully expired cache, existing Set with expired Hash, one rejected token with other bindings continuing, Redis sync failure returning200/false, duplicate messages without repeated alerts, foreground/background/lock-screen behavior and logout/revocation boundaries.

Fifty-one isolated checks exercised the actual new-message branch, sender and cache sending path with simulated dependencies for Redis/database/APNs transport or JWT signing. Full Linux compilation and live Apple/iPhone end-to-end acceptance remain outstanding; this is not production-delivery certification.

### 27.13 Localization and notification extension/badge (2026-12-04)

alert uses title-loc-key/loc-key, resolved from the app's localization resources according to available languages and user system/per-app preferences. No language field or binding request change is required. Add these keys to the main app's Localizable.strings or equivalent String Catalog, with a configured development language and translations. Unsupported languages use resource fallback, not server-side automatic translation. Older clients without these keys do not have guaranteed display text; ship the resources and verify before rollout.

```text
// zh-Hans.lproj/Localizable.strings
"APNS_NEW_MESSAGE_TITLE" = "新消息";
"APNS_NEW_MESSAGE_BODY" = "你收到了一条新消息";

// en.lproj/Localizable.strings
"APNS_NEW_MESSAGE_TITLE" = "New message";
"APNS_NEW_MESSAGE_BODY" = "You have a new message";
```

The exact key is **mutable-content**, integer1 under aps, not mutable-cotent, the string"1" or content-available. Eligible alerts are passed to an embedded UNNotificationServiceExtension. This does not increment the badge automatically.

The client extension can set modified content.badge and invoke contentHandler. The server does not know authoritative client unread totals, so no aps.badge is sent or hardcoded to1; badge1 is an absolute count, not an increment. Shared unread state requires correctly configured App Groups and concurrency/account-switch/deduplication handling. The current generic payload has no message_id; counting notifications alone cannot guarantee accurate unread totals.

Ensure the extension is embedded and signed and completes all paths via contentHandler, including expiration fallback. If it replaces title/body, localize rather than hardcode Chinese; resources used directly by the extension must also belong to its target. Badge modification is not guaranteed if the extension does not execute or times out.

This change affects only generic alert localization/mutable-content; no chat plaintext, routing IDs or new push type. Test Chinese/English, per-app language, foreground/background/lock screen, extension failure/timeouts, badge consistency and account-switch cleanup.

References: [Apple payload localization](https://developer.apple.com/documentation/usernotifications/generating-a-remote-notification), [Notification Service Extension](https://developer.apple.com/documentation/usernotifications/modifying-content-in-newly-delivered-notifications).

## 28. Query available prekeys for an owned device

### 28.1 Request

```http
GET /prekey_inventory
Authorization: Bearer ACCESS_TOKEN
deviceID: 22222222-2222-4222-8222-222222222222
```

Protected GET, no request body. Use an Access Token from completed account/device authentication, not a login_ticket. deviceID is the current account's business-device UUID, not an installation ID. Header names are case-insensitive; the value must be a36-character hyphenated non-nil UUID. Case-variant duplicates visible to the Handler are rejected. The authenticated user is supplied by Router, never by a body field.

Chain: protected main route → UserHandler::getPrekeyNumber → UserService::getPrekeyNumber → UserRepository::getPrekeyNumber.

### 28.2 Success

HTTP200, Content-Type: application/json, Cache-Control: no-store.

```json
{
  "device_id": "22222222-2222-4222-8222-222222222222",
  "available_count": 6
}
```

Nonnegative integer counting only this device's state='available' rows in app.device_one_time_prekeys. Claimed keys and other devices are excluded. An authorized device with no available keys returns200/count0, not404.

One SQL statement checks ownership, active device and active account and computes the count. It does not claim, reserve, lock, modify or return keys, or automatically generate replacements. Inventory is a snapshot: concurrent claims can change it immediately. Rows still visible as available but temporarily locked by another transaction may be counted; a positive count does not guarantee immediate claim success.

### 28.3 Errors

Common error.code/message envelope:

| HTTP | error.code | Condition |
|---|---|---|
| 401 | invalid_access_token / access_token_expired | Router authentication failure |
| 400 | unexpected_request_body | Nonempty GET body |
| 400 | missing_device_id | Missing deviceID header |
| 400 | invalid_device_id | Empty, malformed or nil UUID |
| 400 | duplicate_device_id | Case-variant duplicate headers visible to Handler |
| 403 | device_unavailable | Missing, foreign or inactive device, or inactive account; reasons intentionally combined |
| 503 | database_unavailable | Database connection failure |
| 500 | prekey_inventory_failed | Other query/conversion error |

Handler responses use no-store; earlier Router failures retain existing headers. Invalid request syntax does not query the database.

### 28.4 Client replenishment

1. After account/device authentication, query using the owned device ID. Refresh as appropriate on foregrounding or new-session establishment; do not continuously poll.
2. A suggested client policy is replenishing to30 when fewer than10 remain; the server does not enforce these thresholds.
3. Generate fresh IDs/keypairs and securely save private keys locally before uploading public keys through POST /upload_one_time_prekeys.
4. Existing upload accepts1–10 keys per batch. Serialize batches and coordinate per-device generators to avoid duplicate IDs.
5. Count6 implies a suggested24 replacements:10+10+4. Concurrent claims mean a later inventory need not equal30 exactly.
6. Upload409 prekey_already_exists rolls back the whole batch. A timeout is ambiguous; reconcile before retrying and never discard private keys whose public halves may have committed.
7. On account switching, stop old-account replenishment tasks and use the new account/device credentials. Never reuse A's device identity/private keys as B's.

This endpoint does not fix duplicate claims, wrong target devices or temporarily locked stock.

### 28.5 Ubuntu example

```bash
curl -i --max-time 10 \
  'https://aittelegramapi.uk/prekey_inventory' \
  -H "Authorization: Bearer $ACCESS_TOKEN" \
  -H "deviceID: $DEVICE_ID"
```

No schema migration is needed. The application database role needs SELECT on existing users/user_devices/device_one_time_prekeys. Twenty isolated boundary checks used simulated database/UUID dependencies; full Linux/live database/mobile acceptance remains outstanding.


## 29. Incoming call notification testing (2026-12-07)

### 29.1 Implemented scope

A sends call.requestCall over the existing authenticated WebSocket. The server inserts app.call_records, queries B's active devices and active VoIP bindings, saves a process-local Pool record, then notifies online devices over WebSocket and queues APNs VoIP sends for offline devices through ServiceThreadPool.

Initial invitations and call.answerCall are implemented; see section29.9. Refusal/cancellation/hangup now use call.endCall; see section29.10. Noise/SDP/ICE forwarding is in section29.11; readiness uses call.connected (section29.12); ringing ACK remains unavailable; limited call.callState lookup is described in section29.15. Do not send proposed call.accept, call.end or call.ringing_ack messages expecting implementation. Section27.11 remains the ordinary-alert test; this section adds VoIP testing.

### 29.2 Prepare the receiver

Use the existing login/device identity and WebSocket handshake from section18. Online B only needs a call.incoming handler. For offline B, register its installation and POST /binding_apns_token with B's Bearer token and these body fields:

```json
{
  "installation_id": "55555555-5555-4555-8555-555555555555",
  "secret": "<64-lowercase-hex-installation_secret>",
  "device_id": "44444444-4444-4444-8444-444444444444",
  "environment": "sandbox",
  "push_kind": "voip",
  "token": "<hex-encoded-PushKit-token>"
}
```

Replace placeholders. Use PushKit credentials, not the ordinary alert token; match the actual signed APNs environment. Keep B's account/device/installation/binding active when disconnecting its socket. Logging out or revoking the device is not a suitable offline test. See section27 for installation, account switching and token lifecycle.

The current call path reads bindings directly from the database; a Redis hit is not required. redis_synced is not a delivery receipt.

### 29.3 Caller request

Send this JSON object directly as a WebSocket text message. Do not add the server-internal header/payload_format/payload wrapper:

```json
{
  "type": "call.requestCall",
  "authorization": "Bearer <A_ACCESS_TOKEN>",
  "request_id": "11111111-1111-4111-8111-111111111111",
  "receiver_id": "33333333-3333-4333-8333-333333333333",
  "caller_device_id": "22222222-2222-4222-8222-222222222222",
  "call_type": "audio"
}
```

receiver_id is B's user UUID. caller_device_id must match A's current socket identity; caller_id comes from authentication. All UUIDs must be valid and nonzero. call_type accepts audio/video, defaults to audio. The request still requires an access token after the authenticated handshake; Authorization is also accepted as a field spelling.

request_id correlates responses but is not a persisted idempotency key. Retrying an ambiguous request can create another call even with the same request_id; do not blindly retry.

### 29.4 Caller response and failures

```json
{
  "type": "call.requestCall.result",
  "success": true,
  "request_id": "11111111-1111-4111-8111-111111111111",
  "call_id": "66666666-6666-4666-8666-666666666666"
}
```

This is a WebSocket response, not HTTP. Store call_id against the pending request. Success means record creation/Pool storage and notification attempts, not delivery or acceptance by B. No targets or failed push enqueue may still produce success. APNs is asynchronous and B may receive the invitation before A receives this result.

Errors generally contain type=call.requestCall.result, success=false, optional request_id and error.code/message. Earlier auth/session errors may instead use type=error. Handle invalid_request, session_device_mismatch, device_do_not_match_session, missing_authorization, invalid_access_token, access_token_expired, accessToken_do_not_match_session, database_unavailable, retry_later, server_busy, call_participant_unavailable, call_create_failed and internal_server_error. Fix input/identity failures instead of retrying unchanged. Parsing/queue failures may omit request_id. Database creation and subsequent target lookup/Pool storage are not one atomic transaction; failure may leave a database record.

### 29.5 Online WebSocket invitation

```json
{
  "type": "call.incoming",
  "payload": {
    "call_id": "66666666-6666-4666-8666-666666666666",
    "caller_id": "77777777-7777-4777-8777-777777777777",
    "caller_device_id": "22222222-2222-4222-8222-222222222222",
    "receiver_id": "33333333-3333-4333-8333-333333333333"
  }
}
```

Requests have top-level fields; incoming events nest them in payload. Check receiver_id against the active account, deduplicate by call_id and resolve caller details locally if available. No display_name, call_type, deadline, SDP or ICE is included. Video is accepted/stored in the request but cannot yet be inferred from the invitation; show a generic incoming call and do not automatically start the camera. Do not acknowledge invitations through chat.envelopes.ack; no call-specific ACK exists yet.

### 29.6 Offline PushKit invitation

APNs uses the binding environment, apns-push-type=voip, apns-topic=<actualBundleID>.voip, priority10, expiration0 and the existing .p8 credentials. Do not append .voip to the configured APNS_BUNDLE_ID itself.

```json
{
  "aps": {},
  "type": "call.incoming",
  "payload": {
    "call_id": "66666666-6666-4666-8666-666666666666",
    "caller_id": "77777777-7777-4777-8777-777777777777",
    "caller_device_id": "22222222-2222-4222-8222-222222222222",
    "receiver_id": "33333333-3333-4333-8333-333333333333"
  }
}
```

1. Enable Push Notifications and the Voice over IP background mode, configure CallKit and retain a PKPushRegistry registered for .voIP. Background call audio also needs the Audio background mode.
2. Parse type and payload in the PushKit callback; use the supplied call_id as the CallKit UUID. Waking the app does not automatically connect WebSocket.
3. Promptly report the incoming call to CallKit and correctly complete the PushKit callback. Do not wait for authentication, WebSocket or WebRTC first. Correctly handle duplicate/stale invitations according to PushKit/CallKit requirements rather than silently dropping the callback.
4. **On an incoming VoIP push, the client must proactively establish or restore an authenticated WebSocket; do not wait until the user taps Answer.** PushKit wakes the app and delivers the invitation but does not create this connection. Reuse a working socket for the current account/device, or restore the appropriate credentials, refresh the access token if needed and complete the section18 handshake. Establish signaling in parallel with prompt CallKit reporting, never before reporting as a prerequisite. Later call.callpicked events require a registered online connection. Retry connection failures within the background execution time allowed by the system; receipt is not guaranteed. Limited call.callState lookup for the original selected devices is now available (29.15); no missed-event replay is provided.
5. On answer, send call.answerCall through the authenticated WebSocket as described in section29.9. Refusal/cancellation/hangup use call.endCall (section29.10). Complete CallKit actions correctly and provide local test cleanup; answer success means connecting, not connected media. PushKit calls do not use the ordinary alert Notification Service Extension/mutable-content path.
6. Both notification transports should use one local call manager keyed by call_id. Clean up old-account UI and serialize new bindings on account switch. receiver_id is context, not an authentication credential.

Do not send extra VoIP notifications to cancel calls, deliver chat or keep the app alive. Ordinary alert localization/badge instructions remain in section27.13. [Apple incoming VoIP guidance](https://developer.apple.com/documentation/pushkit/responding-to-voip-notifications-from-pushkit)

### 29.7 Test sequence and diagnostics

| Test | Expected result |
|---|---|
| Deploy current build and bind B's valid PushKit token | Server starts, binding returns200 |
| Keep B online; A creates a call | A gets call_id and B gets matching call.incoming |
| Disconnect B's WebSocket and wait for its online index removal; keep its credentials active | Subsequent new request goes through offline VoIP |
| Use a real device and matching environment | PushKit receives the JSON; CallKit promptly displays the test call |
| B has multiple devices | Online targets use WebSocket; offline targets with valid VoIP bindings get queued sends |
| B has no active VoIP binding | No offline send; caller success alone does not prove delivery |

For the initial online test, connect A and B to the same server process: online directories and CallMap are process-local and cross-process routing is not implemented here.

```bash
sudo journalctl -u cpp-backend-test.service -f -o cat
```

push_enqueued means queued to a socket Worker. apns_accepted means Apple returned success, not that the phone displayed a call. Investigate apns_rejected status/reason, apns_transport_failed, call_voip_send_failed or call_voip_enqueue_failed. One binding failure does not stop the remaining sends.

### 29.8 Current limits

- Online is checked once; missing client ACK or a later disconnect does not trigger delayed VoIP fallback.
- The30-second ringing deadline is checked by a timer that waits one second between scans, as well as before VoIP sending and during answer arbitration. Ringing expiry emits call.timeout; confirmed asynchronous persistence removes the CallMap entry. Delivery is not guaranteed exactly at30 seconds. See section29.14.
- Single-process answer arbitration and call.callpicked delivery to other online devices are implemented. Caller cancellation/refusal/hangup now use call.endCall. Noise/SDP/ICE forwarding is available; busy policy, persistent push retry and full reconnect state recovery remain unavailable; see29.15 for the limited client-reported flow. Locally clean up test UI; do not simulate cancellation with another VoIP push.
- Current identity/device validation does not implement friendship/business call authorization checks.
- A pre-send snapshot does not eliminate races with later cancellation, account switching or binding revocation; strict send fencing is not implemented.
- Explicit ending asynchronously saves the result and removes its Map entry on success. Missing ends, write failures or crashes may leave records; restart clears memory but does not reconcile database history.
- Online and offline invitations have been confirmed by the user on devices. The new answer flow has isolated checks; full build and device acceptance for this flow remain required.


### 29.9 Answer request and post-answer client flow

The implemented flow now covers answer arbitration, notifying A of the winning device and dismissing other online B devices. The resulting state is Connecting; see section29.11 for SDP/ICE forwarding. Readiness is reported through call.connected (section29.12).

Required client sequence:

```text
PushKit VoIP received
    ├─ Promptly report incoming call to CallKit and complete the PushKit callback
    └─ Proactively restore authenticated WebSocket for the called account
          ↓
       Handshake succeeds; process call.incoming / call.answered / call.callpicked
          ↓
       User answers → send call.answerCall on this socket
```

Reuse an existing valid socket. If the user answers before authentication completes, keep one pending answer action and submit it once ready. Connection failure is not answer success. Other B devices must also reconnect proactively after VoIP wakeup to receive call.callpicked. **Connection establishment enables future event delivery, but does not replay an answer decision that happened before registration.** Local timeout/cleanup remains necessary; do not send extra VoIP pushes for cancellation.

#### B sends call.answerCall

After PushKit wakeup, promptly report the incoming CallKit call and restore an authenticated WebSocket in parallel. If the user answers before signaling is ready, retain one pending answer action and send it once the socket is authenticated. Do not create a second call.

```json
{
  "type": "call.answerCall",
  "authorization": "Bearer <B_ACCESS_TOKEN>",
  "request_id": "88888888-8888-4888-8888-888888888888",
  "call_id": "66666666-6666-4666-8666-666666666666",
  "receiver_device_id": "44444444-4444-4444-8444-444444444444"
}
```

Send this object directly, without an internal server wrapper. request_id is a fresh nonzero UUID for this answer operation, not A's original request ID. call_id is the existing invitation ID. receiver_device_id must match B's current socket identity. Do not supply caller identity or receiver_id: the receiver user is taken from authentication.

Pool checks that the authenticated user is the called user, the device was in the original target list, the call is Ringing and its30-second deadline has not passed. These checks and the transition to Connecting are atomic under that call's lock in one process.

#### B receives its result

```json
{
  "type": "call.answerCall.result",
  "success": true,
  "request_id": "88888888-8888-4888-8888-888888888888",
  "call_id": "66666666-6666-4666-8666-666666666666"
}
```

Stop local ringing and show connecting; retain call_id. Complete the relevant CallKit action/audio-session handling correctly. Do not indicate connected media or start actual conversation timing. The server selects a receiver in memory; answer itself does not write the database. Ending later persists the connected timestamp only if one exists.

```json
{
  "type": "call.answerCall.result",
  "success": false,
  "request_id": "88888888-8888-4888-8888-888888888888",
  "call_id": "66666666-6666-4666-8666-666666666666",
  "error": {"code": "call_answer_unavailable", "message": "Call cannot be answered"}
}
```

| Code | Meaning/action |
|---|---|
| invalid_request | Fix missing/malformed/nonzero UUID fields |
| session_device_mismatch / device_do_not_match_session | Check authenticated account/device/socket context |
| Generic auth errors | Use existing token handling; only explicit pre-processing auth rejection establishes that this attempt did not run |
| call_answer_unavailable | Missing call, wrong participant/device, expired or no longer Ringing; not proof of another-device acceptance |
| call_answer_failed | Callback/processing exception; state might already have changed before a notification failed |
| server_busy | Task enqueue failed; correlation fields may be absent |

Answer retries are not idempotent: the winning device resubmitting also gets unavailable because the state is already Connecting. Serialize UI/CallKit answer actions, prevent repeated taps and never replace a known success with a duplicate-request failure. A timeout/disconnection is ambiguous and no state lookup exists. Do not retry indefinitely or create a replacement call automatically. Only a specific other-device event establishes answeredElsewhere; otherwise use appropriate generic local test cleanup.

#### A receives call.answered

```json
{
  "type": "call.answered",
  "payload": {
    "call_id": "66666666-6666-4666-8666-666666666666",
    "receiver_device_id": "44444444-4444-4444-8444-444444444444"
  }
}
```

Only A's original calling device is targeted. Match call_id, stop ringback, store the winning receiver_device_id and show connecting. Use call.handshake and call.signal from section29.11 to target that selected peer.

#### Other online B devices receive call.callpicked

Use the exact event spelling call.callpicked:

```json
{
  "type": "call.callpicked",
  "payload": {
    "call_id": "66666666-6666-4666-8666-666666666666",
    "receiver_device_id": "44444444-4444-4444-8444-444444444444"
  }
}
```

Dismiss the matching local invitation; report the CallKit call ended with answeredElsewhere. The device ID identifies the winner. This event uses WebSocket only, with no VoIP cancellation or offline persistence. A disconnected device cannot currently reconcile missed events after reconnecting and needs local cleanup.

#### Ordering and acceptance tests

The server selects the winner, enqueues the caller/other-device events, then returns the winner's result. Arrival ordering across sockets/Workers is not guaranteed. Handle events/results independently by call_id, deduplicate, and do not wait for every other device to dismiss before showing connecting. Notification failure does not roll back arbitration.

Use A+B1+B2 to test normal answer, simultaneous answers (one succeeds), expired answer, wrong participant/device and repeated answer actions. Verify A learns the winner and the other online B device dismisses its invitation. All actions must reach the process owning the call; this is not cross-process arbitration.

Readiness and Calling transition are documented in section29.12; opaque signaling is in section29.11. Ending events, duration and asynchronous persistence are described in section29.10; answer success remains connecting, not media establishment.


### 29.10 End, refuse or cancel a call: call.endCall (2026-12-08)

#### Request

Send this JSON text object directly on the authenticated WebSocket for A cancelling, B refusing, or either selected participant hanging up:

```json
{
  "type": "call.endCall",
  "authorization": "Bearer <CURRENT_ACTOR_ACCESS_TOKEN>",
  "request_id": "99999999-9999-4999-8999-999999999999",
  "call_id": "66666666-6666-4666-8666-666666666666",
  "device_id": "44444444-4444-4444-8444-444444444444"
}
```

request_id identifies this end operation. All UUIDs must be valid/nonzero. call_id is the original call and device_id must match the socket identity. The field is **device_id**, not receiver_device_id or sender_device_id. User identity is authenticated; do not submit an actor ID, state, reason, timestamps or duration to control the decision.

#### Server transitions and authorization

| Current state | Allowed actor | Transition/reason |
|---|---|---|
| Ringing | Original A calling device | CallEnded / cancelled |
| Ringing | Any original target B device | CallEnded / refused; ends the entire call |
| Connecting / Calling | Original A device or winning B device | CallEnded / hangup |
| CallEnded / missing / already removed | None | call_end_unavailable |

Identity checks and mutation share the call's lock with answer arbitration. If refusal/cancellation wins first, answer fails. If answer wins first, subsequent end authorization uses Connecting rules, so other B devices cannot terminate the selected call. EndCall does not itself reject an expired ring_deadline: explicit cleanup of an expired-but-still-Ringing call can succeed.

#### Request result

```json
{
  "type": "call.endCall.result",
  "success": true,
  "request_id": "99999999-9999-4999-8999-999999999999",
  "call_id": "66666666-6666-4666-8666-666666666666"
}
```

Success means the in-memory call was ended and synchronous notification enqueue handling completed, not peer delivery or database durability. Background persistence/queue failure does not change success to failure. Notifications may arrive before the result.

```json
{
  "type": "call.endCall.result",
  "success": false,
  "request_id": "99999999-9999-4999-8999-999999999999",
  "call_id": "66666666-6666-4666-8666-666666666666",
  "error": {"code": "call_end_unavailable", "message": "Call cannot be ended"}
}
```

| Code | Handling |
|---|---|
| invalid_request | Fix missing/type/UUID/nonzero errors |
| session_device_mismatch / device_do_not_match_session | Fix account/device/socket context |
| Generic auth errors | Existing token handling; only explicit pre-processing auth rejection proves no end was attempted |
| call_end_unavailable | Missing, ended, removed, unauthorized or invalid-state call; cannot distinguish causes |
| call_end_failed | Callback/processing exception; state may already be terminal before notification failed |
| server_busy | Task not accepted; correlation fields may be absent |

Early parsing failures may omit request_id and auth may return type=error. **End requests are not idempotent**: repeating a successful request, even with the same request_id, generally returns unavailable. Do not retry forever or revive ended UI after duplicate failure. Response loss is ambiguous; limited state lookup is documented in29.15; no missed-event replay exists.

#### Ringing notifications by role

| Action | Recipient | Exact type | Client behavior |
|---|---|---|---|
| B1 refuses | B1 | call.callrefuseAccepted | Confirm local refusal and dismiss |
| B1 refuses | A's original device | call.refused | Stop ringback, show refusal |
| B1 refuses | Other B target devices | call.refusedInOtherDevices | Dismiss as refused elsewhere |
| A cancels | A's original device | call.callrefuseAccepted | Confirm local cancellation |
| A cancels | All B target devices | call.callerEndedTheCall | Dismiss as caller cancellation |

Match spelling/case exactly. call.callrefuseAccepted confirms either A's cancellation or B's refusal; interpret it using local role/pending action instead of always saying the called party refused.

All five types share the same payload shape, for example:

```json
{
  "type": "call.refusedInOtherDevices",
  "payload": {"call_id": "66666666-6666-4666-8666-666666666666"}
}
```

They contain no request_id, duration, reason or actor field. Read payload.call_id, stop ringing, clear pending answer and enter a terminal local state. Refused elsewhere is not answeredElsewhere; do not reuse the call.callpicked label/CallKit meaning. Receiving an end notification must not trigger another call.endCall request.

These are online WebSocket events only, with no offline replay or extra VoIP cancellation push.

#### Connecting / Calling notification

Both the original calling device and winning B device receive:

```json
{
  "type": "call.ended",
  "payload": {
    "call_id": "66666666-6666-4666-8666-666666666666",
    "duration": 65
  }
}
```

duration is a nonnegative integer in whole seconds. It is0 if connected_at was never set. connected_at is set only after both peers report call.connected; before that duration is0 and answer acceptance is not the duration start. Ringing notifications do not contain duration.

There is no additional call.callrefuseAccepted in this phase. The sender receives call.ended and its call.endCall.result. Both ends stop media capture/playback, close any created media connection, stop timing and clean up UI/CallKit. No actor/reason is included and nonwinning B devices are not targeted.

#### Local state and ordering

Suggested local-only states include Ending and Ended; Ending is not a new server enum.

```text
Local refusal/cancel/hangup
  → immediately stop local ringing/media, enter Ending, send one request
  → applicable terminal notification or successful result → Ended

Remote terminal notification
  → match call_id, clean up locally, enter Ended; do not echo an end request
```

- Correlate results by top-level request_id/call_id; parse events through payload.call_id.
- Make cleanup locally idempotent: event+result or repeated events must not finish a CallKit action twice.
- Once Ended, late call.answered/call.callpicked cannot return the call to Connecting. Retain recently ended IDs for deduplication. Late PushKit still requires correct system call reporting/termination rather than silent callback dropping.
- Coordinate UI and CallKit actions into a single outgoing request. Ambiguous network results do not justify restoring media or unlimited retries.
- Notifications are sent after unlocking, with no global ordering across threads/Workers. Terminal local state must dominate late nonterminal events.
- Calls remain process-local; all actions must reach their owning process.

#### Asynchronous persistence

EndCall snapshots the result under the record lock, then submits a ServiceThreadPool task calling CallService::finishCall → CallRepository::finishCall. The update writes ended_at (actual TIMESTAMPTZ), duration_seconds and end_reason (cancelled/refused/hangup), plus connected_at when available, preserving an existing database connected value.

After confirmed database success, the task takes the Map write lock, verifies the same object is still stored, then removes that call_id. Write failure, unconfirmed update or enqueue failure retains the CallEnded entry. There is no automatic retry; repeating call.endCall does not resubmit persistence. SQL accepts identical end-data task retries, but that is not client request idempotency.

No client persistence acknowledgment exists. Monitor call_end_save_failed, call_end_save_not_confirmed and call_end_enqueue_failed. Success response is not durable-history confirmation. Timer-driven termination, crash recovery and persistent tasks remain unavailable.

#### Acceptance checks

1. Ringing B1 refuses: B1 confirmation, A refused, online B2 refusedInOtherDevices.
2. Ringing A cancels: A confirmation, online B devices callerEndedTheCall.
3. Connecting winner/A hangs up: both get call.ended, typically duration0; nonwinner is denied.
4. Concurrent refusal/answer respects the per-call lock; duplicate failures never revive UI.
5. Wrong user, A's other device or nonwinning B device cannot end a selected call.
6. Verify database ended_at/duration_seconds/end_reason and successful Map removal against actual schema constraints/permissions.
7. Simulated DB/queue failures retain terminal entries and log errors without changing local cleanup; no automatic retry is promised.

Isolated parsing, notification/persistence and Service/Repository parameter checks passed. Full Linux compilation, live SQL and device acceptance for ending remain deployment checks.


### 29.11 Noise handshake and unified SDP/ICE forwarding (2026-12-08)

call.handshake and call.signal use the same chain: Dispatcher authentication/parse → Worker callback → Pool participant validation → unlocked WebSocket delivery. No database lookup/storage or authorization forwarding is involved. Success is an attempted enqueue, not peer receipt, decryption or media readiness. There is no offline replay, automatic retry or deduplication.

call.handshake accepts authorization, request_id, call_id, device_id and packet_base64, without step/flags, in Connecting only. Clients perform Noise and verify identity/context; the server neither validates cryptographic handshake semantics nor tracks its completion.

Send this object directly for SDP/ICE:

```json
{
  "type": "call.signal",
  "authorization": "Bearer <ACCESS_TOKEN>",
  "request_id": "aaaaaaaa-aaaa-4aaa-8aaa-aaaaaaaaaaaa",
  "call_id": "66666666-6666-4666-8666-666666666666",
  "device_id": "22222222-2222-4222-8222-222222222222",
  "signal_type": "offer",
  "packet_base64": "AQID"
}
```

signal_type must be offer, answer or ice. UUIDs are valid/nonzero and device_id matches the authenticated Session. Base64 is standard padded syntax, with total length divisible by4 (no padding needed for complete groups); decoded data is nonempty and at most64KiB. AQID is only a three-byte syntax example, not valid encrypted signaling. Send actual encrypted packets after authenticated Noise completion; Base64 is not encryption.

Only the original caller and selected called device may send. Pool derives the opposite device from the call, allowing Connecting/Calling for signaling without changing state or connected_at. offer/answer describe SDP, not identity-key exchange.

Sender result:

```json
{
  "type": "call.signal.result",
  "success": true,
  "request_id": "aaaaaaaa-aaaa-4aaa-8aaa-aaaaaaaaaaaa",
  "call_id": "66666666-6666-4666-8666-666666666666"
}
```

Peer event:

```json
{
  "type": "call.signal",
  "payload": {
    "call_id": "66666666-6666-4666-8666-666666666666",
    "sender_device_id": "22222222-2222-4222-8222-222222222222",
    "signal_type": "offer",
    "packet_base64": "AQID"
  }
}
```

Events do not carry request_id/signal_id and are not peer delivery receipts. Match call/device, authenticate/decrypt, then setRemoteDescription for offer/answer or addIceCandidate for ice. Queue ICE until the remote description is installed. Define end-of-candidates and ICE restart generation inside the client protocol; an empty packet is invalid.

Bind call ID, devices, direction and signal type to the cryptographic context; verify outer type matches decrypted content. Cipher framing, nonces/counters and replay handling still require a shared client specification. The server treats payloads as opaque.

Failure codes: invalid_request (type/UUID/Base64), call_signal_unavailable (missing/wrong state/unauthorized participant/no target), call_signal_failed (callback/forward exception), server_busy (queue rejection), plus existing auth/Session errors. Early errors may omit correlation fields. Handshake uses call.handshake.result and call_handshake_unavailable/call_handshake_failed.

Tasks can execute concurrently: **strict per-call forwarding order is not implemented**. Serialize local processing and respect Noise message progression. If the cryptographic transport requires ordered sequence numbers, implement correct packet reordering/framing or add an ordered server queue before claiming reliable end-to-end signaling. A successful forward is not completed Noise or media establishment.

Parser boundary tests and bidirectional Pool routing checks passed with simulated dependencies; full Linux compilation and two-device encrypted WebRTC integration remain pending.


### 29.12 Both peers connected: call.connected (2026-12-08)

Report after local WebRTC PeerConnection reaches connected and required identity/key checks have completed, not merely after SDP receipt, Noise completion or the start of ICE checking. The server accepts authenticated device declarations; it cannot independently prove actual media health.

```json
{
  "type": "call.connected",
  "authorization": "Bearer <ACCESS_TOKEN>",
  "request_id": "bbbbbbbb-bbbb-4bbb-8bbb-bbbbbbbbbbbb",
  "call_id": "66666666-6666-4666-8666-666666666666",
  "device_id": "22222222-2222-4222-8222-222222222222",
  "ok": true
}
```

Use valid nonzero UUIDs and the current Session device. ok is boolean true, never false/1/string. Actor identity comes from authentication. Only original A and winning B devices may report; missing/Ringing/Ended calls are rejected.

The first reporter receives:

```json
{
  "type": "call.connected.result",
  "success": true,
  "request_id": "bbbbbbbb-bbbb-4bbb-8bbb-bbbbbbbbbbbb",
  "call_id": "66666666-6666-4666-8666-666666666666",
  "waiting_for_peer": true,
  "state": "connecting"
}
```

Either A or B may arrive first. The server sets the corresponding caller_connected/receiver_connected flag; success here only acknowledges that endpoint's readiness.

On the second report, one per-call critical section checks both flags, enters Calling and records connected_at once. Both selected devices receive:

```json
{
  "type": "call.established",
  "payload": {
    "call_id": "66666666-6666-4666-8666-666666666666",
    "state": "calling"
  }
}
```

The second reporter receives:

```json
{
  "type": "call.connected.result",
  "success": true,
  "request_id": "cccccccc-cccc-4ccc-8ccc-cccccccccccc",
  "call_id": "66666666-6666-4666-8666-666666666666",
  "waiting_for_peer": false,
  "state": "calling"
}
```

Enter the local in-call business state on call.established or a successful state=calling result. Media need not wait for this acknowledgment. No absolute start timestamp is exposed; local UI timing from receipt can differ slightly, and final server duration is authoritative.

Repeated reports while waiting remain waiting. While Calling they return calling without resetting time or rebroadcasting; after ending/removal they fail. This endpoint does not change ended calls back to active.

Errors use call.connected.result with success=false and error.code/message: invalid_request, call_connected_unavailable, call_connected_failed or server_busy, plus existing authentication/Session errors; early failures may omit correlation fields.

Notifications/results can arrive out of order: late connecting responses cannot downgrade Calling, and late established/results cannot revive Ended UI. Failed notification enqueue logs call_established_notify_failed without rolling back state. There is no offline replay or automatic rebroadcast; an eligible endpoint can make bounded readiness re-reports to recover its result while active, not use this as a general status lookup.

There is no peer-readiness wait timeout, disconnect demotion or connection-generation protocol. Reconnection reports do not restart timing. EndCall uses the first both-ready connected_at to calculate duration and persists it with end data asynchronously; readiness itself performs no database write.

Twenty isolated parser cases and Pool wait/reverse-order/concurrency/idempotency/terminal-state/notify-failure checks passed. Full Linux build and device acceptance remain pending.


### 29.13 iOS implementation guide: Noise, WebRTC, permissions and automatic flow

This section specifies client work on top of existing sections29.3–29.12. The server does not install libraries, verify client static-key identity, run media negotiation or start capture. The client profile below still needs implementation at both ends; documentation is not proof of a working iOS implementation.

#### Components and dependencies

Use one CallCoordinator actor/serial queue per call context to unify UI, PushKit, CallKit, socket and WebRTC events. Separate NoiseSession, WebRTCSession, MediaPermissionManager, CallKitBridge and SignalingTransport. Never mutate call state concurrently from arbitrary SDK callbacks.

Integrate a maintained native iOS WebRTC SDK and a Noise XX implementation, pinning reviewed sources/versions via their supported SPM/Pods/XCFramework/C-bridge packaging. No specific unverified Swift package is assumed. Require Noise_XX_25519_ChaChaPoly_SHA256, prologue support, static-peer key access/validation, three-message read/write, explicit handshake completion, directional transport states and secret cleanup. Run test vectors and cross-client interoperability before network integration. Raw crypto_kx or ad hoc ECDH calls are not a Noise implementation.

#### Permissions and media start gates

Add localized NSMicrophoneUsageDescription and NSCameraUsageDescription. Check AVCaptureDevice authorization for audio/video before configuring capture and request only when appropriate in the foreground. Denied/restricted permissions require a settings explanation, not repeated prompts. Audio calls request the microphone; camera access is for explicitly accepted video. [Apple media authorization](https://developer.apple.com/documentation/avfoundation/requesting-authorization-to-capture-and-save-media)

| Stage | Behavior |
|---|---|
| Caller before dialing | Confirm audio/video choice and required foreground permissions |
| Incoming push/socket invitation | Report CallKit promptly and reconnect signaling; do not start recording/camera |
| Answer action | Check permissions, send one authenticated answer; unavailable authorization must fail/finish correctly instead of hanging the action |
| Selected answer / peer selection | Prepare PeerConnection/tracks and Noise; actual capture remains gated |
| CallKit audio activation | Forward activation to RTCAudioSession and enable audio only with permission and a live accepted call |
| Explicit video consent + camera permission + allowed app state | Start the RTC camera capturer |
| End/refuse/cancel | Stop capture and release resources without waiting for persistence |

Configure AVAudioSession for playAndRecord and voiceChat/videoChat as appropriate to the SDK/system. Coordinate RTCAudioSession manual-audio controls where supported. Forward provider(_:didActivate:) and didDeactivate, enabling/disabling audio units accordingly rather than repeatedly forcing setActive from signaling callbacks. Complete/fail every CallKit action within its supported lifecycle. [Apple activation callback](https://developer.apple.com/documentation/callkit/cxproviderdelegate/provider(_:didactivate:)), [WebRTC audio session interface](https://webrtc.googlesource.com/src/+/eddc465338ebef0993ffc71f607a1b6e6d6f070e/sdk/objc/components/audio/RTCAudioSession.h)

Create initial tracks/transceivers before generating SDP, independently of actual capture start. Do not wait for call.established before adding the initial tracks. For v1, start camera in foreground with consent and stop video capture on backgrounding; keep audio only when permitted. Background camera is system/capability-dependent, not guaranteed by VoIP background mode. [Apple camera interruption](https://developer.apple.com/documentation/avfoundation/avcapturesession/interruptionreason/videodevicenotavailableinbackground)

Current call.incoming has no call_type. Present a generic invitation; validate audio first. Video mode can be conveyed in the authenticated encrypted offer as media_kind and require B's explicit consent. Do not silently start the camera. Showing video before answering needs a future versioned field in both socket and VoIP invitations; this section does not add it.

#### Automatic coordinator transitions

Suggested local states: ringing → answer-pending/peer-selection → NoiseHandshaking → NegotiatingSDP → ConnectingTransport → LocalReadyWaitingPeer → InCall → Ending → Ended. These are local names, not new server enums.

| Event | Automatic action |
|---|---|
| Incoming invitation | Deduplicate call_id, report CallKit and proactively restore authenticated socket |
| User answers | Send one call.answerCall; queue a single intent if socket authentication is pending |
| B answer success | Mark local device selected; initialize Noise responder and WebRTC |
| A receives call.answered | Fix winning device; initialize Noise initiator and send message1 |
| call.callpicked | End the nonwinner and cancel all preparation |
| call.handshake | Verify call/device and drive the Noise state machine |
| Authenticated Noise complete | A produces initial offer; B waits for it |
| Local ICE | Queue before Noise readiness; encrypt/send afterward |
| call.signal | Reorder, authenticate/decrypt, then dispatch to WebRTC |
| PeerConnection connected | Report call.connected after identity/key checks |
| waiting_for_peer | Keep the existing connection; do not restart Noise or WebRTC |
| established/calling result | Enter InCall; media need not wait for server acknowledgment |
| End event/local hangup | Unified terminal cleanup |

Every asynchronous completion checks call_id and a local instance generation; Ended never revives. Buffer bounded early Noise before B's answer result, and early call.answered before A's creation result until associated with the pending call. Do not start capture for an unknown call ID. Deduplicate all result/event paths.

#### Noise identity and handshake profile

A is initiator, winning B is responder. Create a new Noise instance/ephemeral keys per call; do not consume chat OPKs or mutate the chat ratchet. Fix Noise_XX_25519_ChaChaPoly_SHA256 and reject silent downgrade.

Fetch identity/protocol_suite using /user_devices and signed material from /get_device_key_bundle when required, verifying it under the existing client trust model. The current example uses X25519/XEdDSA: equal32-byte length does not establish compatibility with Ed25519 or a Noise static identity. Bind the Noise static key to a trusted device identity, either through explicitly reviewed compatible reuse or an authenticated dedicated-key binding carried in handshake payloads. Never repurpose chat prekeys or disclose private keys. Unknown/changed identity follows the existing trust policy. This document does not add a server key-registration API or claim the existing client already verifies such a binding.

Define identical prologue bytes as a compact UTF-8 JSON array in fixed order, with lowercase UUIDs:

```json
["call-signal-v1","66666666-6666-4666-8666-666666666666","77777777-7777-4777-8777-777777777777","22222222-2222-4222-8222-222222222222","33333333-3333-4333-8333-333333333333","44444444-4444-4444-8444-444444444444"]
```

Order: version label, call ID, A user, A device, B user, selected B device. Take values from confirmed context, never an untrusted packet's replacement identity. Base64 raw library-produced handshake bytes through call.handshake, without step/flags:

```text
A WriteMessage1 → B ReadMessage1
B WriteMessage2 → A ReadMessage2
A WriteMessage3 → B ReadMessage3
Authenticated completion → directional Noise transport states
```

B must verify message3 before transport processing; buffer early signals. Any identity/handshake/AEAD failure terminates this attempt without plaintext/chat-ratchet fallback. A server handshake acknowledgment is not cryptographic success. [Noise specification](https://noiseprotocol.org/noise.html)

#### Client transport framing v1 for out-of-order server tasks

This is a required shared client profile, not new server-parsed fields. Upgrade both ends together; do not mix raw transport-ciphertext clients with this profile. Handshake messages remain raw Noise handshake bytes.

For call.signal, Base64 encodes:

```text
8-byte unsigned big-endian sequence || Noise transport ciphertext
```

Each direction starts at seq0 and increases once per encrypted transport message. Buffer by sequence and feed only the next contiguous ciphertext to the normal receiving Noise state. Authenticated plaintext repeats sequence/context, for example:

```json
{
  "v": 1,
  "seq": "0",
  "call_id": "66666666-6666-4666-8666-666666666666",
  "sender_device_id": "22222222-2222-4222-8222-222222222222",
  "signal_type": "offer",
  "body": {"type": "offer", "sdp": "v=0\r\n...", "media_kind": "audio"}
}
```

seq is a decimal string internally for cross-language precision. Answer body contains type=answer/sdp; ice contains candidate/sdpMid/sdpMLineIndex. After decryption, verify seq, call/device and signal_type against the expected context and outer header. The clear sequence prefix is untrusted until authenticated comparison; never use it for unbounded allocation or arbitrary nonce skipping.

Discard already consumed sequences. Bound reordering (initial policy may be128 packets/1MiB total and5-second missing-sequence timeout), then end on overflow/gaps instead of feeding the wrong nonce. Do not reset counters or re-encrypt different content with a reused nonce. Future retransmission must resend original ciphertext with deduplication; there is currently no peer ACK/recovery protocol.

Limit client-v1 plaintext JSON to32KiB to allow encryption/framing overhead; the server decoded maximum remains64KiB and the Noise library's limit also applies. Fail oversize rather than inventing chunking. Received events have no request_id/signal_id; sequence comes from this framing. Cross-client framing tests are required before claiming reliable encrypted signaling.

#### WebRTC negotiation and capture flow

Configure functional STUN/TURN and verify relay-only operation. The server currently provides neither TURN credentials nor ICE-server discovery; use deployment-provided configuration with short-lived credentials, not an embedded long-term TURN management secret.

1. Create one PeerConnection per call and register ICE, connection-state and remote-track callbacks before negotiation.
2. Prepare required tracks/transceivers before SDP, keeping capture gates closed as needed. After authenticated Noise completion, only A creates the initial offer, sets it locally, encrypts it and sends call.signal/offer.
3. B verifies/decrypts offer, installs remote description, then creates/sets local answer and encrypts/sends call.signal/answer. Respect media_kind/consent and permission constraints.
4. A installs the authenticated remote answer. Check every asynchronous error and local generation before progressing.
5. Send candidates as produced, not after all gathering finishes. Queue local candidates before Noise readiness and remote candidates before the corresponding remote description.
6. Define end-of-candidates inside encrypted ice body (for example end_of_candidates:true); an empty packet is invalid. Initial v1 supports one negotiation; do not invent unversioned ICE restart behavior or reset Noise counters.
7. Report call.connected only for overall PeerConnection connected plus authenticated identity/key state. signalingState stable, remote-track arrival, answer receipt or gathering completion alone is insufficient. Independently test actual audio playback/capture and video first frames.

WebRTC uses its own DTLS-SRTP media protection; Noise authenticates/encrypts SDP/ICE and its fingerprints, not a replacement hand-written media cipher. [WebRTC negotiation and ICE](https://webrtc.org/getting-started/peer-connections)

#### Failures, teardown and acceptance

Use bounded local timeouts for socket restore, Noise, SDP/ICE and peer readiness. These are client timers, not server timeout broadcasts. Give transient disconnected a bounded recovery window; failed/timeouts terminate v1 rather than endlessly recreating sockets/PeerConnections. Full reconnect/generation/renegotiation recovery remains undefined.

Local end stops capture immediately and submits one call.endCall. Remote terminal events clean up without echoing another end request. Stop camera capturer, disable audio units, remove renderers/tracks, close PeerConnection, destroy Noise/ephemeral keys, cancel ICE/reordering/timer queues and pending answer actions. Correctly finish CallKit actions once; distinguish answeredElsewhere from refused elsewhere. Do not wait for async database persistence.

Acceptance order: Noise vectors and identity/tamper/replay tests; foreground permissions and denial/revocation; two-way audio on Wi-Fi; cellular↔Wi-Fi and forced TURN; explicitly accepted foreground video and background stop; multi-device answer and early-event buffering; reordered/duplicate/missing signal handling; duplicate readiness, end/established races and complete media/key teardown.

This section changes documentation only. Libraries, the client profile, iOS permissions/audio routing and real-device end-to-end behavior must still be implemented and verified by the client team.

### 29.14 Ringing timeout event: call.timeout (2026-12-14)

This is a server-originated event on an authenticated WebSocket, not a new client request or an HTTP endpoint.

At call creation the server sets a30-second monotonic-clock ringing deadline. The Pool timer waits one second between scans and only ends expired Ringing calls. Scheduling, scan and delivery delays mean the event is not guaranteed exactly at30 seconds. Connecting and Calling are unaffected.

Answer and timeout decisions use the same per-call lock. An accepted answer enters Connecting and prevents ringing expiry. A timeout enters CallEnded, so later answers return call_answer_unavailable. Answers after the deadline are rejected even before the timer scans the entry.

The server attempts to notify A's original calling device and all B target devices stored for this call:

```json
{
  "type": "call.timeout",
  "payload": {
    "call_id": "550e8400-e29b-41d4-a716-446655440000",
    "state": "timeout"
  }
}
```

There is no success, request_id, duration or end_reason field. The event state string is timeout; the internal terminal state is CallEnded. A stops ringback and shows no answer. B stops ringing and dismisses the incoming-call UI, optionally showing a local missed call. This is neither refusal nor answeredElsewhere.

Match call_id before cleanup. End the corresponding CallKit call using the existing local UUID mapping and an appropriate role-specific reason (unanswered for an unanswered incoming call), settle pending system actions, cancel timers, stop capture and release PeerConnection and temporary Noise keys. Do not ACK this event or echo call.endCall. Repeated terminal events are harmless; late incoming/answered/established events must not resurrect an ended call or affect a different call.

Notifications run outside call locks; one device's send exception does not stop other targets. Delivery requires a currently routable WebSocket. There is no VoIP cancellation push or offline replay; limited reconnect lookup is documented in29.15. Clients still establish an authenticated WebSocket after VoIP wakeup and retain bounded local ringing cleanup. A delayed VoIP invitation is not proof the call remains answerable.

Persistence is asynchronous: end_reason=timeout, duration_seconds=0 and connected_at remains null. Confirmed persistence removes the matching in-memory entry. Enqueue/save failures are logged without automatic retry. Receiving this event does not confirm database commit; close the UI without waiting for persistence. Connecting/media-readiness timeouts remain client-managed, distinct from ringing expiry.

Test unanswered expiry, all online B devices closing, answer/timeout races, accepted calls surviving the ringing deadline, duplicate/late terminal events and local cleanup when offline delivery is missed.


### 29.15 Client-reported interruption and single-end recovery (2026-12-15)

**Scope.** This section covers client-reported media loss. Section 29.16 covers server probes triggered by Pong timeout and ending calls when both devices are offline. Recovery remains limited to the original caller and selected answering device, with no offline replay, cross-process recovery or recovery-generation isolation.

Send the complete wire JSON below over an authenticated WebSocket. Unlike older call endpoints, these two endpoints use an outer type and inner payload:

```json
{"type":"call.mediaState","payload":{"authorization":"Bearer <ACCESS_TOKEN>","request_id":"request UUID","call_id":"call UUID","device_id":"local device UUID","report_seq":1,"media_state":"disconnected"}}
```

Only disconnected is supported. report_seq is a positive integer increasing independently for each call and reporting device; retries reuse the original sequence, including across socket reconnects. Duplicate/older reports are ignored. The first recovery report clears both readiness flags, sets Connecting and reconnect=true, starts a30-second deadline and preserves the original connected_at. Later reports in that recovery neither restart the deadline nor clear readiness again. The reporter's signaling flag becomes true; the peer's flag follows the online directory snapshot.

call.mediaState.result uses top-level request_id/call_id/success. success=true only means the void callback returned, including ignored/no-op reports; it does not prove media recovery or even a state transition. Errors include invalid_request, server_busy, call_media_state_failed; authentication/session failures use type=error.

If the peer socket is offline, the reporter receives:

```json
{"type":"call.reconnecting","payload":{"call_id":"call UUID","report_seq":1,"reason":"peer_signaling_offline","reconnect_timeout_seconds":30}}
```

If online, the peer receives:

```json
{"type":"call.peerMediaDisconnected","payload":{"call_id":"call UUID","sender_device_id":"reporter UUID","report_seq":1,"reconnect_timeout_seconds":30}}
```

The online peer checks local media and queries call state before coordinating negotiation. The30 seconds is the recovery budget, not permission to restart a local deadline for every event. Actual remaining time is not returned.

After restoring the original account/device's authenticated socket, B sends:

```json
{"type":"call.callState","payload":{"authorization":"Bearer <ACCESS_TOKEN>","request_id":"request UUID","call_id":"call UUID","device_id":"local device UUID"}}
```

Eligible Connecting/Calling entries before the recovery deadline return:

```json
{"type":"call.reconnecting","payload":{"call_id":"call UUID","state":"alive","reconnecting":true}}
```

The query sets the querying device's signaling flag true. While reconnect=true, the peer also receives this event to allow caller-led negotiation. Alive means the in-memory call remains eligible, not that media is connected; ordinary active calls can also return it. It resets neither deadline nor readiness. No request_id or remaining time is returned; serialize queries by call_id.

Otherwise an asynchronous Pool→service pool→CallService→CallRepository query fetches only ended records accessible to the user and active device. Response type is call.callState.result with top-level success=true and payload containing call_id, state=ended, reconnecting=false, caller_id, receiver_id, call_type, started_at, connected_at, ended_at, duration_seconds and end_reason. Timestamps are Unix milliseconds; connected_at is null when never connected. Historical end_reason may be empty. Database notifications omit request_id. A missing, unauthorized, not-yet-ended or not-yet-persisted record returns success=false/code=call_state_unavailable, not proof of resumability or termination. Query failures use call_state_query_failed; task enqueue failure can also produce server_busy. Retry only within a bounded budget to cover the asynchronous persistence window, then safely clean up locally.

Resume sequence:

1. B restores its socket and queries. After alive/peer notification, the original caller A alone initiates offer. Serialize recovery and deduplicate events; do not generate simultaneous offers or send requestCall/answerCall again.
2. Reuse the existing Noise transport state, increasing nonces and encrypted signaling sequences. Exchange encrypted offer/answer/ice via call.signal using the existing wire format and client profile; WebRTC ICE restart may be used. Do not reset counters with old keys or downgrade to plaintext. call.handshake can be forwarded while Connecting, but the server does not coordinate fresh Noise handshakes. If transport state is lost or negotiation cannot be safely disambiguated, end v1's call and let the user start another.
3. Each endpoint sends the original call.connected only after its own WebRTC is ready again. The first waits; after both flags and signaling flags are true, the server clears reconnect/deadline, enters Calling and broadcasts call.established again. Original connected_at is retained; recovery does not restart duration.
4. Only established ends the recovery UI. Terminal events win over late alive/established. Suppress stale client callbacks/readiness tasks: no server recovery generation exists to reject old connected reports or signaling, so arbitrary multi-round reordering and simultaneous loss are not guaranteed.

On expiry the timer ends the call and sends the original caller and winning receiver:

```json
{"type":"call.ended","payload":{"call_id":"call UUID","duration":60,"reason":"reconnect_timeout"}}
```

Stop CallKit/UI, capture, PeerConnection and temporary keys without echoing endCall. Duration includes recovery waiting. Database end_reason remains timeout. Persistence/removal is asynchronous without durable retry; offline endpoints may miss the event. Local deadlines and the status query remain necessary.

Test reporter-online/peer-offline, peer socket restoration/query, caller-led signaling, both-ready completion, online signaling/media loss, one-ready waiting, duplicate reports without deadline extension, successful recovery cancelling old timeout, timeout history lookup and authorization rejection. See 29.16 for server probe and both-offline termination tests.

### 29.16 Pong timeout and server media probe

The WebSocket library handles Ping/Pong control frames. The worker checks heartbeat every 5 seconds, sends Ping after more than 30 seconds idle and closes after 10 seconds awaiting Pong, subject to scan and scheduling delay. The server checks the device, worker, file descriptor and session ID against the current online entry. Only a matched removal due to Pong timeout triggers this call workflow. Normal Close, I/O errors and device revocation use their respective session cleanup paths.

For a Connecting or Calling call, the server marks the disconnected participant's signaling flag false. If the other selected device is online and recovery has yet to start, it receives:

```json
{"type":"call.mediaProbe","payload":{"call_id":"call UUID","probe_id":1,"response_timeout_seconds":5}}
```

Check the current local WebRTC media state and respond promptly with the same probe_id. Use connected for healthy media and disconnected for media loss:

```json
{"type":"call.mediaState","payload":{"authorization":"Bearer <ACCESS_TOKEN>","request_id":"request UUID","call_id":"call UUID","device_id":"local device UUID","probe_id":1,"media_state":"connected"}}
```

- A probe reply uses the positive integer probe_id and must come from the current probe target before the deadline. Expired or stale replies are rejected. Spontaneous loss reports continue to use report_seq as described in 29.15.
- A valid connected reply returns call.mediaState.result, clears the deadline and consecutive timeout counter, and preserves the call state. After 15 seconds, the server probes again if the peer remains offline. When both devices are online, the timer clears pending probe state.
- A valid disconnected reply enters the existing 30-second recovery flow in 29.15. The online device receives call.reconnecting with probe_id, reason=peer_signaling_offline and reconnect_timeout_seconds=30. The returning peer restores its authenticated socket and sends call.callState, then both endpoints follow the existing caller-led signaling and call.connected flow.
- After the first 5-second expiry, the server retries once with a fresh probe_id and another 5-second window. The second expiry ends the call if one endpoint remains online. The server sends call.ended with payload.reason=probe_timeout and saves the same end_reason. The call timer waits roughly one second between scans, so deadlines are subject to scheduling delay.
- When Pong-triggered detection finds both devices offline, it ends the call and removes the active device index immediately. It logs call_both_devices_offline and asynchronously saves end_reason=timeout. A returning endpoint can query call.callState, which may temporarily return call_state_unavailable before persistence.

Probe and end events require a routable WebSocket. Exercise normal Pong, successful second probe, two expiries, healthy media followed by another probe, loss followed by recovery, both endpoints offline, and an old session expiring after the replacement session registers. Relevant logs include call_media_probe_sent, call_media_probe_timeout, call_reconnect_report, call_reconnect_completed and call_both_devices_offline.

### GET `/own_avatar`

Requires `Authorization: Bearer <access_token>`. Send an empty body. On HTTP 200, `avatar_id` is a UUID and `updated_at` is the avatar update time in Unix milliseconds. Both fields are null if the user has no avatar. On reconnect, compare `avatar_id` with the cached value and use the existing download endpoint if it changed. A request body returns HTTP 400 with `unexpected_request_body`.
