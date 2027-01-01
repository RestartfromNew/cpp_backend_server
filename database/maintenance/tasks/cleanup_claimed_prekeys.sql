-- Delete one batch of one-time prekeys claimed more than seven days ago.
-- 从领取时间开始计算，按设备和预密钥编号共同定位，避免误删其他设备的同编号密钥。
WITH expired AS (
    SELECT device_id, prekey_id
    FROM app.device_one_time_prekeys
    WHERE state = 'claimed'
      AND claimed_at < NOW() - INTERVAL '7 days'
    ORDER BY claimed_at, device_id, prekey_id
    LIMIT 1000
    FOR UPDATE SKIP LOCKED
), deleted AS (
    DELETE FROM app.device_one_time_prekeys AS pk
    USING expired AS e
    WHERE pk.device_id = e.device_id
      AND pk.prekey_id = e.prekey_id
    RETURNING 1
)
SELECT NOW() AS executed_at,
       'device_one_time_prekeys' AS table_name,
       COUNT(*) AS deleted_count
FROM deleted;
