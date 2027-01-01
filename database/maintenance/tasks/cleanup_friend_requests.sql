-- Delete accepted or rejected friend requests processed more than 30 days ago.
-- 从处理时间起算，保留待处理和已取消的申请，不修改正式好友关系。
WITH expired AS (
    SELECT id
    FROM app.friend_request
    WHERE status IN ('accepted', 'rejected')
      AND processed_at < NOW() - INTERVAL '30 days'
    ORDER BY processed_at, id
    LIMIT 1000
    FOR UPDATE SKIP LOCKED
),
deleted AS (
    DELETE FROM app.friend_request AS fr
    USING expired AS e
    WHERE fr.id = e.id
    RETURNING 1
)
SELECT NOW() AS executed_at,
       'friend_request' AS table_name,
       COUNT(*) AS deleted_count
FROM deleted;
