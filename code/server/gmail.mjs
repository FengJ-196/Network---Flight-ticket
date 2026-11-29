import { spawn } from 'node:child_process';
import { createHash, randomBytes } from 'node:crypto';
import { once } from 'node:events';
import { link, mkdir, open, readFile, rename, rm } from 'node:fs/promises';
import { createServer } from 'node:http';
import { homedir } from 'node:os';
import { dirname, join, resolve } from 'node:path';
import { stdin } from 'node:process';

const configHome = process.platform === 'win32'
  ? process.env.LOCALAPPDATA || join(homedir(), 'AppData', 'Local')
  : process.env.XDG_CONFIG_HOME || join(homedir(), '.config');
const profileFile = resolve(process.env.FLIGHT_GMAIL_PROFILE || join(configHome, 'FlightTicket', 'gmail-oauth.json'));
const SEND_SCOPE = 'https://www.googleapis.com/auth/gmail.send';
const GOOGLE_TOKEN = 'https://oauth2.googleapis.com/token';
const GMAIL_SEND = 'https://gmail.googleapis.com/gmail/v1/users/me/messages/send';
const REQUEST_TIMEOUT = 12_000;
const AUTH_TIMEOUT = 5 * 60_000;
const EXIT_AUTH_NEEDED = 2;

class AuthorizationRequired extends Error {}

async function readConfig(file, errorMessage) {
  try {
    return JSON.parse((await readFile(file, 'utf8')).replace(/^\uFEFF/, ''));
  } catch {
    throw new AuthorizationRequired(errorMessage);
  }
}

function validateClient(client) {
  if (typeof client?.client_id !== 'string' || !/^[A-Za-z0-9_-]+\.apps\.googleusercontent\.com$/.test(client.client_id) ||
      typeof client.client_secret !== 'string' || !client.client_secret) {
    throw new AuthorizationRequired('Use the Google OAuth client JSON for a Desktop app.');
  }
  return { client_id: client.client_id, client_secret: client.client_secret };
}

async function readDesktopClient(file) {
  const config = await readConfig(file, 'Could not read the Google Desktop OAuth client JSON.');
  return validateClient(config?.installed);
}

function validateProfile(client, record) {
  if (!address(record?.sender) || typeof record.refreshToken !== 'string' || !record.refreshToken) {
    throw new AuthorizationRequired('The Gmail authorization is incomplete. Run authorize again.');
  }
  return { client, sender: record.sender, refreshToken: record.refreshToken };
}

async function readProfile() {
  const record = await readConfig(profileFile, 'Could not read the local Gmail authorization. Run authorize with your Desktop OAuth client JSON.');
  return validateProfile(validateClient(record?.client), record);
}

async function tokenRequest(client, fields) {
  const body = new URLSearchParams({
    client_id: client.client_id,
    client_secret: client.client_secret,
    ...fields,
  });
  const response = await fetch(GOOGLE_TOKEN, {
    method: 'POST', body, redirect: 'error',
    signal: AbortSignal.timeout(REQUEST_TIMEOUT),
  });
  const result = await response.json().catch(() => ({}));
  if (!response.ok) {
    if ([400, 401, 403].includes(response.status)) {
      throw new AuthorizationRequired('Google rejected the OAuth grant. Verify the OAuth client and authorize Gmail again.');
    }
    throw new Error('Google OAuth returned HTTP ' + response.status + '.');
  }
  if (typeof result?.access_token !== 'string' || !result.access_token ||
      typeof result.token_type !== 'string' || result.token_type.toLowerCase() !== 'bearer') {
    throw new Error('Google did not return an OAuth access token.');
  }
  return result;
}

function address(value) {
  return typeof value === 'string' && value.length <= 254 &&
    /^[A-Za-z0-9._+-]{1,64}@[A-Za-z0-9.-]+\.[A-Za-z0-9]+$/.test(value);
}

async function getSender(accessToken) {
  const response = await fetch('https://openidconnect.googleapis.com/v1/userinfo', {
    headers: { Authorization: 'Bearer ' + accessToken }, redirect: 'error',
    signal: AbortSignal.timeout(REQUEST_TIMEOUT),
  });
  if (!response.ok) throw new Error('Google could not verify the sender address.');
  const identity = await response.json();
  if (identity.email_verified !== true || !address(identity.email)) {
    throw new AuthorizationRequired('Choose a Google account with a verified sender address.');
  }
  return identity.email;
}

async function saveAuthorization(authorization, replace = true) {
  await mkdir(dirname(profileFile), { recursive: true, mode: 0o700 });
  const temporary = profileFile + '.' + randomBytes(8).toString('hex');
  const output = await open(temporary, 'wx', 0o600);
  try {
    try {
      await output.writeFile(JSON.stringify(authorization) + '\n');
    } finally {
      await output.close();
    }
    if (replace) await rename(temporary, profileFile);
    else await link(temporary, profileFile);
  } catch (error) {
    if (!replace && error.code === 'EEXIST') {
      throw new AuthorizationRequired('A local Gmail profile already exists. The existing authorization was preserved.');
    }
    throw error;
  } finally {
    await rm(temporary, { force: true });
  }
}

async function migrateAuthorization() {
  const client = await readDesktopClient('google-oauth-client.json');
  const legacy = await readConfig('gmail-oauth-token.json', 'Run migrate from the directory that contains the existing Gmail authorization.');
  if (legacy?.clientId !== client.client_id) {
    throw new AuthorizationRequired('The existing Gmail authorization belongs to a different OAuth client.');
  }
  await saveAuthorization(validateProfile(client, legacy), false);
  console.log('Existing Gmail authorization copied to the local user profile.');
}

function browserReply(response, status, message) {
  response.writeHead(status, {
    'Content-Type': 'text/plain; charset=utf-8',
    'Cache-Control': 'no-store',
    Connection: 'close',
    'Referrer-Policy': 'no-referrer',
    'X-Content-Type-Options': 'nosniff',
  });
  response.end(message);
}

function openBrowser(url) {
  const [program, ...args] = process.platform === 'win32'
    ? ['rundll32.exe', 'url.dll,FileProtocolHandler']
    : [process.platform === 'darwin' ? 'open' : 'xdg-open'];
  const browser = spawn(program, [...args, url], { detached: true, stdio: 'ignore' });
  browser.once('error', () => console.log('Open the link above manually.'));
  browser.unref();
}

async function authorize(clientFile, openLink) {
  const client = clientFile ? await readDesktopClient(clientFile) : (await readProfile()).client;
  const verifier = randomBytes(32).toString('base64url');
  const state = randomBytes(32).toString('base64url');
  let callback;
  const received = new Promise(resolve => { callback = resolve; });
  let handled = false;
  let redirect;
  const server = createServer((request, response) => {
    if (!redirect || request.method !== 'GET' || request.headers.host !== redirect.host ||
        !request.url?.startsWith('/?')) {
      return browserReply(response, 404, 'Page not found.');
    }
    const query = new URL(request.url, redirect).searchParams;
    if (handled || query.getAll('state').length !== 1 || query.get('state') !== state) {
      return browserReply(response, 400, 'Invalid OAuth callback. Return to the FlightTicket terminal.');
    }
    handled = true;
    const codes = query.getAll('code');
    callback({ code: codes.length === 1 && !query.has('error') ? codes[0] : null, scope: query.get('scope'), response });
  });
  server.listen(0, '127.0.0.1');
  await once(server, 'listening');
  redirect = new URL('http://127.0.0.1:' + server.address().port + '/');
  const url = new URL('https://accounts.google.com/o/oauth2/v2/auth');
  url.search = new URLSearchParams({
    client_id: client.client_id,
    redirect_uri: redirect.href,
    response_type: 'code',
    scope: 'openid email ' + SEND_SCOPE,
    access_type: 'offline',
    prompt: 'consent select_account',
    code_challenge: createHash('sha256').update(verifier).digest('base64url'),
    code_challenge_method: 'S256',
    state,
  }).toString();
  console.log('Open this Google authorization link in your browser within five minutes.');
  console.log(url.href);
  if (openLink) openBrowser(url.href);
  const timeout = setTimeout(() => callback(null), AUTH_TIMEOUT);
  let approval;
  try {
    approval = await received;
    if (!approval) throw new Error('OAuth authorization timed out. Run authorize again.');
    if (!approval.code) throw new Error('Google authorization was declined or incomplete.');
    const token = await tokenRequest(client, {
      grant_type: 'authorization_code',
      code: approval.code,
      code_verifier: verifier,
      redirect_uri: redirect.href,
    });
    const granted = typeof token.scope === 'string' ? token.scope : approval.scope;
    if (!granted?.trim().split(/\s+/).includes(SEND_SCOPE)) {
      throw new AuthorizationRequired('Gmail sending permission was missing. On the Google consent screen, select the permission to send email on your behalf, then continue.');
    }
    if (typeof token.refresh_token !== 'string' || !token.refresh_token) {
      throw new AuthorizationRequired('Gmail sending was approved. Google did not return a refresh token for background delivery. Run authorize again with the intended sender account.');
    }
    const sender = await getSender(token.access_token);
    await saveAuthorization({ client, sender, refreshToken: token.refresh_token });
    browserReply(approval.response, 200, 'Gmail authorization saved. You can close this tab and return to FlightTicket.');
    const masked = sender[0] + '***' + sender.slice(sender.indexOf('@'));
    console.log('Gmail authorization saved for ' + masked + '. The FlightTicket server can now use this authorization.');
  } catch (error) {
    if (approval) {
      browserReply(approval.response, 400, error instanceof AuthorizationRequired ?
        error.message : 'Authorization could not be saved. Check the FlightTicket terminal.');
    }
    throw error;
  } finally {
    clearTimeout(timeout);
    server.close();
  }
}

async function readJob() {
  const chunks = [];
  let length = 0;
  for await (const chunk of stdin) {
    length += chunk.length;
    if (length > 2048) throw new Error('Email job is too large.');
    chunks.push(chunk);
  }
  const job = JSON.parse(Buffer.concat(chunks).toString('utf8'));
  if (!address(job?.recipient) || typeof job.booking !== 'string' ||
      typeof job.ticket !== 'string' || !/^BK-[a-f0-9]{16}$/.test(job.booking) ||
      !/^ET-[a-f0-9]{24}$/.test(job.ticket)) {
    throw new Error('Email job has invalid fields.');
  }
  return job;
}

function message(sender, { recipient, booking, ticket }) {
  return Buffer.from([
    'From: ' + sender,
    'To: ' + recipient,
    'Date: ' + new Date().toUTCString(),
    'Subject: Your flight e-ticket ' + booking,
    'MIME-Version: 1.0',
    'Content-Type: text/plain; charset=UTF-8',
    '',
    'Booking code: ' + booking,
    'E-ticket code: ' + ticket,
    '',
  ].join('\r\n')).toString('base64url');
}

async function send() {
  const job = await readJob();
  const { client, sender, refreshToken } = await readProfile();
  const token = await tokenRequest(client, { grant_type: 'refresh_token', refresh_token: refreshToken });
  const response = await fetch(GMAIL_SEND, {
    method: 'POST',
    headers: { Authorization: 'Bearer ' + token.access_token, 'Content-Type': 'application/json' },
    body: JSON.stringify({ raw: message(sender, job) }),
    redirect: 'error',
    signal: AbortSignal.timeout(REQUEST_TIMEOUT),
  });
  if (!response.ok) {
    const result = await response.json().catch(() => ({}));
    const errors = Array.isArray(result?.error?.errors) ? result.error.errors : [];
    const details = Array.isArray(result?.error?.details) ? result.error.details : [];
    const reasons = [...errors, ...details].map(error => error?.reason ?? '');
    if (reasons.some(reason => ['SERVICE_DISABLED', 'accessNotConfigured'].includes(reason))) {
      throw new AuthorizationRequired('The Gmail API is disabled in the Google Cloud project that owns this OAuth client. Enable Gmail API, then restart the server.');
    }
    if (reasons.some(reason => ['ACCESS_TOKEN_SCOPE_INSUFFICIENT', 'insufficientPermissions'].includes(reason))) {
      throw new AuthorizationRequired('The Gmail access token lacks permission to send email. Run authorize again and select the Gmail sending permission.');
    }
    const throttled = reasons.some(reason => /(?:rate.?limit|daily.?limit|quota)/i.test(reason));
    if (response.status === 401 || (response.status === 403 && !throttled)) {
      throw new AuthorizationRequired('Gmail API denied sending. Check that it is enabled and OAuth sending was approved.');
    }
    throw new Error('Gmail API returned HTTP ' + response.status + '.');
  }
  const receipt = await response.json();
  if (typeof receipt?.id !== 'string' || !receipt.id) throw new Error('Gmail did not return a message ID.');
}

const action = process.argv[2];
try {
  if (action === 'authorize') {
    const options = process.argv.slice(3);
    const files = options.filter(option => option !== '--open');
    if (files.length > 1) throw new Error('Usage: node gmail.mjs authorize [desktop-client.json] [--open]');
    await authorize(files[0], options.includes('--open'));
  } else if (action === 'migrate') await migrateAuthorization();
  else if (action === 'send') await send();
  else throw new Error('Usage: node gmail.mjs authorize [desktop-client.json] [--open] or node gmail.mjs migrate');
} catch (error) {
  const safe = error instanceof AuthorizationRequired || action !== 'send' ||
    /^(?:Email job|Google OAuth returned|Google did not return|Gmail API returned|Gmail did not return)/.test(error.message);
  console.error(safe ? error.message : 'Gmail delivery could not complete. Check network access and try again.');
  process.exitCode = error instanceof AuthorizationRequired ? EXIT_AUTH_NEEDED : 1;
}
