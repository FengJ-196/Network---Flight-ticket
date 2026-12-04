-- Freeze the original six daily services at their December 2026 demo dates.
CREATE TEMP TABLE new_services AS
WITH RECURSIVE days(day) AS (
    VALUES ('2026-12-05')
    UNION ALL SELECT date(day, '+1 day') FROM days WHERE day < '2027-01-03'
), services(base, number, airline, origin, dest, local_time, minutes, price, seats, premium, business) AS (
    VALUES
    ('F1001','VN213','Vietnam Airlines','HAN','SGN','06:00',130,1850000,40,2200000,2800000),
    ('F1002','VJ131','VietJet Air',    'HAN','SGN','07:30',130,1290000,35,0,0),
    ('F1003','QH201','Bamboo Airways', 'HAN','SGN','09:15',125,1590000,28,0,0),
    ('F1004','VN215','Vietnam Airlines','HAN','SGN','14:00',130,1750000,22,0,0),
    ('F2001','VN220','Vietnam Airlines','SGN','HAN','18:00',130,1950000,30,2300000,2900000),
    ('F2002','VJ136','VietJet Air',    'SGN','HAN','19:30',125,1350000,18,0,0)
), schedule AS (
    SELECT CASE WHEN day = '2026-12-05' THEN base ELSE base || '-' || day END AS id,
           services.*, CAST(strftime('%s', day || 'T' || local_time || ':00+07:00') AS INTEGER) AS depart
    FROM days CROSS JOIN services
)
SELECT * FROM schedule s WHERE NOT EXISTS (
    SELECT 1 FROM flights f WHERE f.id = s.id
       OR (f.origin = s.origin AND f.destination = s.dest AND f.depart = s.depart AND f.number = s.number)
);

INSERT INTO flights (id, number, airline, origin, destination, depart, arrive, status)
SELECT id, number, airline, origin, dest, depart, depart + minutes * 60, 'SCHEDULED' FROM new_services;

INSERT INTO inventory (flight, class, price, seats, capacity)
SELECT id, 'ECONOMY', price, seats, seats FROM new_services UNION ALL
SELECT id, 'PREMIUM_ECONOMY', premium, 8, 8 FROM new_services WHERE premium > 0 UNION ALL
SELECT id, 'BUSINESS', business, 4, 4 FROM new_services WHERE business > 0;

DROP TABLE temp.new_services;
