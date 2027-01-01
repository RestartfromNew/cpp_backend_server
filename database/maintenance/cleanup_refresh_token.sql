-- Delete one bounded batch of expired or revoked refresh credentials.
-- 过期或撤销任一条件满七天即可入选。被其他事务锁定的行留给后续批次。
-- 让遇到错误的时候停止执行并返回非零退出码


WITH expired_tokens AS (
    SELECT id
    FROM app.refresh_tokens
    WHERE expires_at <= NOW() - INTERVAL '7 days'
       OR revoked_at <= NOW() - INTERVAL '7 days'
    ORDER BY id
    LIMIT 1000
    FOR UPDATE SKIP LOCKED
),
deleted AS (
    DELETE FROM app.refresh_tokens AS rt
    USING expired_tokens AS et
    WHERE rt.id = et.id
    RETURNING rt.id
)
SELECT
    NOW() AS executed_at,
    COUNT(*) AS deleted_count
FROM deleted;
