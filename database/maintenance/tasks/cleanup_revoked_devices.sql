-- Remove superseded versions independently, including those on active devices.
-- 只按复合主键删除选中的旧版本，避免误删同一设备的当前密钥。
WITH stale AS (
    SELECT device_id, key_version
    FROM app.device_key_bundles
    WHERE is_current IS FALSE
    ORDER BY device_id, key_version
    LIMIT 1000
    FOR UPDATE SKIP LOCKED
), deleted AS (
    DELETE FROM app.device_key_bundles k
    USING stale s
    WHERE k.device_id = s.device_id AND k.key_version = s.key_version
    RETURNING 1
)
SELECT NOW() AS executed_at, COUNT(*) AS stale_keys_deleted FROM deleted;

-- Clean credentials and remove unreferenced devices in one transaction.
-- 两批独立限额。保留历史消息的设备清完凭据后，不再占用第一批名额。
DO $cleanup$
DECLARE
    devices uuid[];
    candidate uuid;
    key_count bigint;
    prekey_count bigint;
    token_count bigint;
    binding_count bigint;
    device_count integer := 0;
    conflicts integer := 0;
BEGIN
    SELECT ARRAY(
        SELECT d.device_id
        FROM app.user_devices d
        WHERE d.status = 'revoked'
          AND d.revoked_at < NOW() - INTERVAL '7 days'
          AND (
              EXISTS (SELECT 1 FROM app.device_key_bundles k WHERE k.device_id = d.device_id)
              OR EXISTS (SELECT 1 FROM app.device_one_time_prekeys p WHERE p.device_id = d.device_id)
              OR EXISTS (SELECT 1 FROM app.refresh_tokens t WHERE t.device_id = d.device_id)
              OR EXISTS (SELECT 1 FROM app.push_bindings b WHERE b.device_id = d.device_id)
          )
        ORDER BY d.revoked_at, d.device_id
        LIMIT 1000
        FOR UPDATE OF d SKIP LOCKED
    ) INTO devices;

    -- 只按设备清理，不能影响同一账号的其他设备。
    DELETE FROM app.device_key_bundles WHERE device_id = ANY(devices);
    GET DIAGNOSTICS key_count = ROW_COUNT;
    DELETE FROM app.device_one_time_prekeys WHERE device_id = ANY(devices);
    GET DIAGNOSTICS prekey_count = ROW_COUNT;
    DELETE FROM app.refresh_tokens WHERE device_id = ANY(devices);
    GET DIAGNOSTICS token_count = ROW_COUNT;
    DELETE FROM app.push_bindings WHERE device_id = ANY(devices);
    GET DIAGNOSTICS binding_count = ROW_COUNT;

    -- 历史引用消失后，即使设备早已没有凭据，也能在后续批次被删除。
    FOR candidate IN
        SELECT d.device_id
        FROM app.user_devices d
        WHERE d.status = 'revoked'
          AND d.revoked_at < NOW() - INTERVAL '7 days'
          AND NOT EXISTS (SELECT 1 FROM app.device_key_bundles k WHERE k.device_id = d.device_id)
          AND NOT EXISTS (SELECT 1 FROM app.device_one_time_prekeys p WHERE p.device_id = d.device_id)
          AND NOT EXISTS (SELECT 1 FROM app.refresh_tokens t WHERE t.device_id = d.device_id)
          AND NOT EXISTS (SELECT 1 FROM app.push_bindings b WHERE b.device_id = d.device_id)
          AND NOT EXISTS (SELECT 1 FROM app.attachment a WHERE a.uploader_device_id = d.device_id)
          AND NOT EXISTS (SELECT 1 FROM app.message_envelopes m WHERE m.sender_device_id = d.device_id)
          AND NOT EXISTS (SELECT 1 FROM app.message_envelopes m WHERE m.recipient_device_id = d.device_id)
        ORDER BY d.revoked_at, d.device_id
        LIMIT 1000
        FOR UPDATE OF d SKIP LOCKED
    LOOP
        BEGIN
            DELETE FROM app.user_devices WHERE device_id = candidate;
            IF FOUND THEN
                device_count := device_count + 1;
            END IF;
        EXCEPTION WHEN foreign_key_violation THEN
            -- 额外外键或并发引用只阻止本台设备删除，已清理的凭据仍可提交。
            conflicts := conflicts + 1;
        END;
    END LOOP;
    RAISE NOTICE 'credential_devices=%, device_keys_deleted=%, prekeys_deleted=%, tokens_deleted=%, bindings_deleted=%, devices_deleted=%, fk_conflicts=%',
        cardinality(devices), key_count, prekey_count, token_count, binding_count, device_count, conflicts;
END;
$cleanup$;
