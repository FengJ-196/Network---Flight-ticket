import { randomUUID } from 'node:crypto';
import { readFile } from 'node:fs/promises';
import { createServer } from 'node:http';
import { createConnection } from 'node:net';

const HOST = '127.0.0.1';
const webPort = readPort(process.env.FLIGHT_WEB_PORT, 8080);
const tcpPort = readPort(process.env.FLIGHT_TCP_PORT, 9000);
const commands = new Set([
  'REGISTER', 'LOGIN', 'LOGOUT', 'SEARCH_FLIGHTS', 'COMPARE_FLIGHTS', 'BOOK_FLIGHT',
  'LIST_BOOKINGS', 'GET_BOOKING', 'CHANGE_BOOKING', 'CANCEL_BOOKING', 'PRINT_TICKET',
  'GET_NOTIFICATIONS', 'ADMIN_UPDATE_FLIGHT',
]);
const staticFiles = new Map([
  ['/', ['index.html', 'text/html; charset=utf-8']],
  ['/styles.css', ['styles.css', 'text/css; charset=utf-8']],
  ['/app.js', ['app.js', 'text/javascript; charset=utf-8']],
  ['/hero.png', ['hero.png', 'image/png']],
]);
const sessions = new Map();
const frameLimit = 1024 * 1024;
const requestLimit = 32 * 1024;
const sessionLifetime = 30 * 60_000;
const uuid = /^[0-9a-f]{8}(?:-[0-9a-f]{4}){3}-[0-9a-f]{12}$/;
const utf8 = new TextDecoder('utf-8', { fatal: true });

class HttpError extends Error {
  constructor(status, message) {
    super(message);
    this.status = status;
  }
}

function readPort(value, fallback) {
  if (value == null) return fallback;
  const port = Number(value);
  if (!Number.isInteger(port) || port < 1 || port > 65535) throw new Error(`Invalid port ${value}`);
  return port;
}

function object(value) {
  return value !== null && typeof value === 'object' && !Array.isArray(value);
}

class FlightConnection {
  socket = null;
  token = null;
  profile = null;
  pending = null;
  queue = Promise.resolve();
  jobs = 0;
  events = new Set();
  touched = Date.now();

  status() {
    return { online: Boolean(this.socket?.readyState === 'open'), profile: this.profile };
  }

  publish(event, payload) {
    const line = `event: ${event}\ndata: ${JSON.stringify(payload)}\n\n`;
    for (const response of this.events) {
      if (response.writableLength > frameLimit) response.destroy();
      else response.write(line);
    }
  }

  disconnect() {
    this.socket?.destroy();
    for (const response of this.events) response.end();
  }

  connect() {
    if (this.socket?.readyState === 'open') return Promise.resolve(this.socket);
    if (this.socket?.connecting) return this.opening;
    const socket = this.socket = createConnection({ host: HOST, port: tcpPort });
    socket.setNoDelay(true);
    let partial = Buffer.alloc(0);
    socket.on('data', chunk => {
      try {
        let offset = 0;
        while (offset < chunk.length) {
          const newline = chunk.indexOf(10, offset);
          const slice = chunk.subarray(offset, newline < 0 ? chunk.length : newline);
          if (partial.length + slice.length > frameLimit) throw new Error('Frame too large');
          const frame = partial.length ? Buffer.concat([partial, slice]) : slice;
          if (newline < 0) { partial = frame; break; }
          partial = Buffer.alloc(0);
          this.handleFrame(JSON.parse(utf8.decode(frame)));
          offset = newline + 1;
        }
      } catch {
        socket.destroy();
      }
    });
    socket.on('error', () => {});
    this.opening = new Promise((resolve, reject) => {
      const timeout = setTimeout(() => socket.destroy(), 2500);
      socket.once('connect', () => {
        clearTimeout(timeout);
        this.publish('status', this.status());
        resolve(socket);
      });
      socket.once('close', () => {
        clearTimeout(timeout);
        reject(new HttpError(503, 'The C flight server is unavailable. Check that it is running.'));
        const loggedOut = this.logoutSocket === socket;
        if (loggedOut) this.logoutSocket = null;
        if (this.socket !== socket) return;
        this.socket = null;
        this.token = null;
        this.profile = null;
        this.finish(new HttpError(502, 'The flight server disconnected. Sign in again and check the result before repeating a booking or update.'));
        if (loggedOut) this.connect().catch(() => {});
        else this.publish('status', this.status());
      });
    });
    return this.opening;
  }

  handleFrame(frame) {
    if (!object(frame) || !object(frame.data)) throw new Error('Invalid C reply');
    if (frame.type === 'NOTIFY') {
      if (frame.id !== null || !this.token || frame.sessionId !== this.token) throw new Error('Invalid push');
      if (frame.data.kind === 'FLIGHT_CANCELLED' && this.profile) {
        // The push does not carry a current balance. The next known balance replaces this value.
        this.profile = { ...this.profile, balance: null };
        this.publish('status', this.status());
      }
      this.publish('notification', { ...frame.data, date: frame.date });
      return;
    }
    const request = this.pending;
    if (!request || frame.id !== request.id || frame.type !== `${request.type}_RESP` ||
        frame.date !== request.date || typeof frame.code !== 'string') throw new Error('Unmatched C reply');
    const previousProfile = this.profile;
    if (frame.code === 'OK' && ['REGISTER', 'LOGIN'].includes(request.type)) {
      if (typeof frame.sessionId !== 'string' || !frame.sessionId) throw new Error('Missing token');
      this.token = frame.sessionId;
      const { username, role, balance } = frame.data;
      this.profile = { username, role, balance: balance ?? null };
    } else {
      if (frame.sessionId !== this.token) throw new Error('Invalid session');
      if (frame.code === 'OK' && request.type === 'LOGOUT') {
        this.profile = null;
        this.token = null;
        this.logoutSocket = this.socket;
      } else if (frame.code === 'OK' && this.profile && Number.isSafeInteger(frame.data.balanceAfter)) {
        this.profile = { ...this.profile, balance: frame.data.balanceAfter };
      }
    }
    const { code, data, message } = frame;
    this.finish(null, { code, data, message, ...this.status() });
    if (previousProfile !== this.profile) this.publish('status', this.status());
    if (this.logoutSocket === this.socket) this.socket.end();
  }

  finish(error, result) {
    const request = this.pending;
    if (!request) return;
    this.pending = null;
    clearTimeout(request.timer);
    if (error) request.reject(error);
    else request.resolve(result);
  }

  call(type, data, id) {
    this.touched = Date.now();
    if (this.jobs >= 12) throw new HttpError(429, 'Too many requests. Wait for the current operation to finish.');
    this.jobs += 1;
    const request = this.queue.then(async () => {
      const socket = await this.connect();
      const date = new Date().toISOString();
      return new Promise((resolve, reject) => {
        const timer = setTimeout(() => {
          this.finish(new HttpError(504, 'The flight server timed out. Check the result before repeating a booking or update.'));
          socket.destroy();
        }, 14_000);
        this.pending = { type, id, date, timer, resolve, reject };
        socket.write(`${JSON.stringify({ type, id, sessionId: this.token, date, data })}\n`);
      });
    });
    this.queue = request.catch(() => {}).finally(() => { this.jobs -= 1; });
    return request;
  }
}

function json(response, status, data) {
  response.writeHead(status, { 'Content-Type': 'application/json; charset=utf-8', 'Cache-Control': 'no-store' });
  response.end(JSON.stringify(data));
}

function getSession(request, response) {
  const cookie = (request.headers.cookie ?? '').split(';').map(value => value.trim())
    .find(value => value.startsWith('flight_browser='))?.slice('flight_browser='.length);
  const known = sessions.get(cookie);
  if (known) {
    known.touched = Date.now();
    return known;
  }
  if (sessions.size >= 48) throw new HttpError(503, 'Too many browser sessions. Try again shortly.');
  const id = randomUUID();
  const session = new FlightConnection();
  sessions.set(id, session);
  response.setHeader('Set-Cookie', `flight_browser=${id}; Path=/; HttpOnly; SameSite=Strict`);
  return session;
}

async function readRequest(request) {
  if (request.headers['content-type']?.split(';')[0].trim() !== 'application/json') {
    throw new HttpError(415, 'Send an application/json request.');
  }
  if (Number(request.headers['content-length']) > requestLimit) throw new HttpError(413, 'Request is too large.');
  let total = 0;
  const chunks = [];
  for await (const chunk of request.iterator({ destroyOnReturn: false })) {
    total += chunk.length;
    if (total > requestLimit) {
      request.resume();
      throw new HttpError(413, 'Request is too large.');
    }
    chunks.push(chunk);
  }
  try { return JSON.parse(utf8.decode(Buffer.concat(chunks))); }
  catch { throw new HttpError(400, 'Invalid JSON request.'); }
}

const server = createServer(async (request, response) => {
  response.setHeader('X-Content-Type-Options', 'nosniff');
  response.setHeader('Referrer-Policy', 'no-referrer');
  response.setHeader('Content-Security-Policy', "default-src 'self'; object-src 'none'; base-uri 'none'; frame-ancestors 'none'");
  const host = request.headers.host;
  if (host !== `${HOST}:${webPort}` && host !== `localhost:${webPort}`) return json(response, 400, { message: 'Use the local preview URL.' });
  const path = request.url;
  try {
    if (request.method === 'GET' && path === '/favicon.ico') {
      response.writeHead(204);
      return response.end();
    }
    if (request.method === 'GET' && staticFiles.has(path)) {
      const [name, mime] = staticFiles.get(path);
      const bytes = await readFile(new URL(name, import.meta.url)).catch(error => {
        if (error.code === 'ENOENT') throw new HttpError(404, 'Asset not found.');
        throw error;
      });
      response.writeHead(200, { 'Content-Type': mime, 'Content-Length': bytes.length, 'Cache-Control': 'no-cache' });
      return response.end(bytes);
    }
    if (request.method === 'GET' && path === '/api/session') {
      const session = getSession(request, response);
      await session.connect().catch(() => {});
      return json(response, 200, session.status());
    }
    if (request.method === 'GET' && path === '/api/events') {
      const session = getSession(request, response);
      if (session.events.size >= 6) return json(response, 429, { message: 'Too many open tabs for this session.' });
      response.writeHead(200, { 'Content-Type': 'text/event-stream', 'Cache-Control': 'no-store', Connection: 'keep-alive' });
      response.write(`event: status\ndata: ${JSON.stringify(session.status())}\n\n`);
      session.events.add(response);
      const keepAlive = setInterval(() => response.write(': heartbeat\n\n'), 20_000);
      response.once('close', () => { clearInterval(keepAlive); session.events.delete(response); });
      return;
    }
    if (request.method === 'POST' && path === '/api/request') {
      if (request.headers.origin !== `http://${host}`) throw new HttpError(403, 'Open the browser client from its local URL.');
      const payload = await readRequest(request);
      if (!object(payload) || !commands.has(payload.type) || !object(payload.data) ||
          typeof payload.id !== 'string' || !uuid.test(payload.id)) {
        throw new HttpError(400, 'Invalid flight request.');
      }
      const session = getSession(request, response);
      return json(response, 200, await session.call(payload.type, payload.data, payload.id));
    }
    return json(response, 404, { message: 'Page not found.' });
  } catch (error) {
    if (!response.headersSent) {
      if (!(error instanceof HttpError)) console.error(error);
      json(response, error.status ?? 500, { message: error.status ? error.message : 'The browser bridge encountered an error.' });
    } else response.destroy();
  }
});

setInterval(() => {
  for (const [id, session] of sessions) {
    if (session.events.size || session.jobs || Date.now() - session.touched < sessionLifetime) continue;
    session.disconnect();
    sessions.delete(id);
  }
}, 60_000).unref();

server.listen(webPort, HOST, () => console.log(`FlightTicket browser client: http://${HOST}:${webPort}/ (TCP ${HOST}:${tcpPort})`));
