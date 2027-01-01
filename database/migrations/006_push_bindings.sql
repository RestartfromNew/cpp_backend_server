-- Create APNs channel storage for existing installations.
-- 排查设备切号时先区分安装身份和推送绑定，再对照 ApnsRepository 的事务。
-- 前置：app.installations 已按 docs/Apns.md 和安装登记 SQL 创建。
-- 在目标数据库由有建表/授权权限的用户执行；程序不会自动执行此迁移。
BEGIN;

CREATE TABLE app.push_bindings (
    installation_id UUID NOT NULL REFERENCES app.installations(installation_id),
    environment TEXT NOT NULL CHECK (environment IN ('sandbox', 'production')),
    push_kind TEXT NOT NULL CHECK (push_kind IN ('alert', 'voip')),
    user_id UUID NOT NULL REFERENCES app.users(id),
    device_id UUID NOT NULL REFERENCES app.user_devices(device_id),
    token TEXT NOT NULL CHECK (
        octet_length(token) BETWEEN 2 AND 1024
        AND octet_length(token) % 2 = 0
        AND token ~ '^[0-9a-f]+$'
    ),
    binding_id UUID NOT NULL UNIQUE,
    revision BIGINT NOT NULL CHECK (revision > 0),
    state TEXT NOT NULL CHECK (state IN ('active', 'disabled', 'invalid')),
    created_at TIMESTAMPTZ NOT NULL DEFAULT clock_timestamp(),
    updated_at TIMESTAMPTZ NOT NULL DEFAULT clock_timestamp(),
    token_registered_at TIMESTAMPTZ NOT NULL DEFAULT clock_timestamp(),
    PRIMARY KEY (installation_id, environment, push_kind)
);

-- 防止同一个投递地址在同一渠道/环境同时属于多个有效绑定。
CREATE UNIQUE INDEX push_bindings_active_token_idx
    ON app.push_bindings (environment, push_kind, token)
    WHERE state = 'active';

CREATE INDEX push_bindings_device_idx
    ON app.push_bindings (user_id, device_id)
    WHERE state = 'active';

GRANT USAGE ON SCHEMA app TO backend_manager;
GRANT SELECT, INSERT, UPDATE, DELETE ON app.push_bindings TO backend_manager;

COMMIT;
