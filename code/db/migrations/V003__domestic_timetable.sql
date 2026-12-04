-- Stable service numbers use the original airport order, independent of future catalog edits.
CREATE TEMP TABLE seed_dates AS
WITH RECURSIVE days(day) AS (
    VALUES ('2026-12-05')
    UNION ALL SELECT date(day, '+1 day') FROM days WHERE day < '2027-02-28'
)
SELECT day, CAST(strftime('%s', day) AS INTEGER) / 86400 AS day_number
FROM days WHERE NOT EXISTS (
    SELECT 1 FROM demo_days d WHERE d.day = CAST(strftime('%s', days.day) AS INTEGER) / 86400
);

CREATE TEMP TABLE new_departures AS
WITH airports(position, code) AS (
    VALUES (0,'HAN'),(1,'SGN'),(2,'DAD'),(3,'BMT'),(4,'CAH'),(5,'CXR'),(6,'VCA'),(7,'HPH'),
           (8,'VCL'),(9,'VCS'),(10,'DIN'),(11,'VDH'),(12,'DLI'),(13,'HUI'),(14,'UIH'),(15,'PQC'),
           (16,'PXU'),(17,'VKG'),(18,'THD'),(19,'TBB'),(20,'VDO'),(21,'VII'),(22,'LTH')
), slots(reverse, afternoon, suffix, hour) AS (
    VALUES (0,0,'AM',8),(0,1,'PM',15),(1,0,'AM',11),(1,1,'PM',19)
), services AS (
    SELECT CASE WHEN reverse THEN a.code ELSE h.code END AS origin,
           CASE WHEN reverse THEN h.code ELSE a.code END AS destination,
           printf('DM%03d',100 + h.position*200 + a.position*4 + reverse*2 + afternoon) AS number,
           h.code = 'HAN' AND a.code = 'SGN' AS trunk,
           a.code = 'LTH' AS long_thanh, slots.*
    FROM airports h JOIN airports a ON a.position > h.position CROSS JOIN slots
    WHERE h.position IN (0,1) AND (a.code <> 'LTH' OR h.code = 'HAN')
), schedule AS (
    SELECT origin || '-' || destination || '-' || suffix || '-' || day AS id,
           services.*, day_number * 86400 + (hour - 7) * 3600 AS depart
    FROM services CROSS JOIN seed_dates WHERE NOT long_thanh OR day >= '2026-12-24'
)
SELECT * FROM schedule s WHERE NOT EXISTS (SELECT 1 FROM flights f WHERE f.id = s.id);

INSERT INTO flights (id, number, airline, origin, destination, depart, arrive, status)
SELECT id, number, 'Demo Air', origin, destination, depart,
       depart + 60 * CASE WHEN trunk THEN 130 ELSE 90 END, 'SCHEDULED' FROM new_departures;

INSERT INTO inventory (flight, class, price, seats, capacity)
SELECT id, 'ECONOMY', CASE WHEN afternoon THEN 1250000 ELSE 1650000 END, 32, 32 FROM new_departures UNION ALL
SELECT id, 'PREMIUM_ECONOMY', 2200000, 8, 8 FROM new_departures WHERE trunk AND NOT afternoon UNION ALL
SELECT id, 'BUSINESS', 2800000, 4, 4 FROM new_departures WHERE trunk AND NOT afternoon;

INSERT INTO demo_days (day) SELECT day_number FROM seed_dates;
DROP TABLE temp.new_departures;
DROP TABLE temp.seed_dates;
