-- Reproducible local demo logins. Each hash uses PBKDF2-HMAC-SHA256 with
-- 120000 iterations and its own 16-byte salt, as in common/crypto.c.
INSERT INTO users (username, email, salt, hash, role, balance)
VALUES
    ('testuser', 'testuser@example.invalid',
     '14dc23928b414b930be31dd447e03ff9',
     '8852f07d8202215814f263986e5201043eb137422ffa61dba9ccb4bc7201d0e6',
     'USER', 5000000),
    ('demo_admin', '',
     'ac4e4019f81458f79c5bede82e47a34e',
     'bd052aed24161e19c36663a9a1983c2642d12970c89aa41a7654c5a032746d8e',
     'ADMIN', 0)
ON CONFLICT(username) DO NOTHING;
