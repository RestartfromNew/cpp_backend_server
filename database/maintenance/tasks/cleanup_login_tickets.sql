-- Delete one batch of login tickets expired for more than 24 hours.
-- 已消费和未消费的票据统一从过期时间起算，日志只记录删除数量。
WITH expired AS (
    SELECT ticket_hash
    FROM app.login_tickets
    WHERE expires_at < NOW() - INTERVAL '24 hours'
    ORDER BY expires_at, ticket_hash
    LIMIT 1000
    FOR UPDATE SKIP LOCKED
),
deleted AS (
    DELETE FROM app.login_tickets AS t
    USING expired AS e
    WHERE t.ticket_hash = e.ticket_hash
    RETURNING 1
)
SELECT NOW() AS executed_at,
       'login_tickets' AS table_name,
       COUNT(*) AS deleted_count
FROM deleted;
