-- Purge one batch of message envelopes seven days after the first recipient ACK.
-- 同一设备对双向共用 MAX(seq) + 1。必须存在更高序号，才能安全删除旧信封。
-- 保留撤回事件供 wasRevoked 查询。消息表和附件文件由各自的策略管理。
WITH expired AS (
    SELECT e.envelope_id
    FROM app.message_envelopes e
    WHERE e.received_at IS NOT NULL
      AND e.received_at < NOW() - INTERVAL '168 hours'
      AND COALESCE(e.event_type, 'message') = 'message'
      AND EXISTS (
          SELECT 1 FROM app.message_envelopes newer
          WHERE newer.seq > e.seq
            AND ((newer.sender_device_id = e.sender_device_id
                  AND newer.recipient_device_id = e.recipient_device_id)
              OR (newer.sender_device_id = e.recipient_device_id
                  AND newer.recipient_device_id = e.sender_device_id))
      )
    ORDER BY e.received_at, e.envelope_id
    LIMIT 1000
    FOR UPDATE OF e SKIP LOCKED
),
deleted AS (
    DELETE FROM app.message_envelopes AS env
    USING expired AS e
    WHERE env.envelope_id = e.envelope_id
    RETURNING 1
)
SELECT NOW() AS executed_at,
       'message_envelopes' AS table_name,
       COUNT(*) AS deleted_count
FROM deleted;
