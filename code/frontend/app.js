const $ = selector => document.querySelector(selector);
const searchForm = $('#search-form');
const adminForm = $('#admin-form');
const dialog = $('#modal');
const state = {
  view: 'flights', profile: null, search: null, results: null,
  leg: 'outbound', outbound: null, compare: new Set(), unread: 0,
};
const classes = { ECONOMY: 'Economy', PREMIUM_ECONOMY: 'Premium economy', BUSINESS: 'Business' };
const statuses = { TICKETED: 'Ticketed', CANCELLED: 'Cancelled', FLIGHT_CANCELLED: 'Flight cancelled' };
const events = { DELAY: 'Flight delayed', SCHEDULE_CHANGE: 'Schedule changed', FLIGHT_CANCELLED: 'Flight cancelled' };
const moneyFormat = new Intl.NumberFormat('en-US', { style: 'currency', currency: 'VND', currencyDisplay: 'code' });
const calendarFormat = new Intl.DateTimeFormat('en-GB', { day: 'numeric', month: 'short', year: 'numeric', timeZone: 'Asia/Ho_Chi_Minh' });
const clockFormat = new Intl.DateTimeFormat('en-GB', { hour: '2-digit', minute: '2-digit', timeZone: 'Asia/Ho_Chi_Minh' });

const h = value => String(value ?? '').replace(/[&<>"']/g, char => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' })[char]);
const money = value => moneyFormat.format(value);
const day = (days = 0) => new Date(Date.now() + (days * 24 + 7) * 3600_000).toISOString().slice(0, 10);
const calendar = value => calendarFormat.format(new Date(value.length === 10 ? `${value}T12:00:00+07:00` : value));
const clock = value => clockFormat.format(new Date(value));
const time = minutes => `${Math.floor(minutes / 60) ? `${Math.floor(minutes / 60)}h ` : ''}${minutes % 60}m`;

function feedback(element, message = '') {
  if (!element) return;
  element.textContent = message;
  element.hidden = !message;
}

let toastTimer;
function toast(message, error = false) {
  const element = $('#toast');
  element.textContent = message;
  element.dataset.error = error;
  element.hidden = false;
  clearTimeout(toastTimer);
  toastTimer = setTimeout(() => { element.hidden = true; }, error ? 8500 : 5000);
}

function showOnline(online) {
  $('#connection').dataset.status = online ? 'online' : 'offline';
  $('#connection-label').textContent = online ? 'Server online' : 'Server unavailable';
}

function adopt(response) {
  if ('online' in response) showOnline(response.online);
  if (!('profile' in response)) return;
  const previousUser = state.profile?.username;
  const previousRole = state.profile?.role;
  state.profile = response.profile;
  if (previousUser !== state.profile?.username) {
    state.unread = 0;
    updateBadge();
  }
  $('#account-button').textContent = state.profile?.username ?? 'Sign in';
  $('#admin-nav').hidden = state.profile?.role !== 'ADMIN';
  if (state.view === 'admin' && state.profile?.role !== 'ADMIN') navigate('flights');
  if (previousRole !== state.profile?.role && state.results) renderFlights();
}

async function request(type, data = {}) {
  const body = JSON.stringify({ type, data, id: crypto.randomUUID() });
  const options = { method: 'POST', headers: { 'Content-Type': 'application/json' }, body };
  let response;
  try { response = await fetch('/api/request', options); }
  catch { response = await fetch('/api/request', options); }
  const result = await response.json();
  adopt(result);
  if (!response.ok || result.code !== 'OK') {
    const field = result.data?.field;
    throw new Error(`${result.message ?? 'Request failed.'}${field ? ` Check ${field}.` : ''}`);
  }
  return result.data;
}

async function withButton(button, work, errorBox) {
  if (button?.disabled) return;
  if (button) button.disabled = true;
  feedback(errorBox);
  try { await work(); }
  catch (error) {
    if (errorBox?.isConnected) feedback(errorBox, error.message);
    else toast(error.message, true);
  } finally {
    if (button) button.disabled = false;
  }
}

function empty(title, subtitle, action = '') {
  return `<div class="empty-state"><h3>${h(title)}</h3><p>${h(subtitle)}</p>${action}</div>`;
}

const signInButton = '<button class="button button-primary" type="button" data-action="sign-in">Sign in</button>';
const formFeedback = '<p class="inline-feedback" role="alert" hidden></p>';

function navigate(view) {
  if (view === 'admin' && state.profile?.role !== 'ADMIN') return;
  state.view = view;
  document.querySelectorAll('.view').forEach(element => { element.hidden = element.id !== `view-${view}`; });
  document.querySelectorAll('.nav-button').forEach(button => {
    const active = button.dataset.view === view;
    button.classList.toggle('active', active);
    if (active) button.setAttribute('aria-current', 'page');
    else button.removeAttribute('aria-current');
  });
  if (view === 'bookings') void loadBookings();
  if (view === 'notifications') void loadNotifications();
}

function modal(title, subtitle, body, wide = false) {
  dialog.classList.toggle('wide', wide);
  $('#modal-content').innerHTML = `<div class="modal-header"><div><h2 id="modal-title">${h(title)}</h2>
    ${subtitle ? `<p class="muted">${h(subtitle)}</p>` : ''}</div>
    <button type="button" class="close-modal" data-action="close" aria-label="Close">×</button></div>${body}`;
  if (!dialog.open) dialog.showModal();
  dialog.scrollTop = 0;
}

function showAuth(register = false) {
  modal(register ? 'Create your account' : 'Sign in', register ? 'New accounts start with 5,000,000 VND in demo balance.' : 'Access your bookings and account balance.',
    `<form class="modal-body" data-form="${register ? 'register' : 'login'}">
      <label class="field"><span>Username</span><input name="username" autocomplete="username" maxlength="32" ${register ? 'minlength="3"' : ''} required></label>
      ${register ? '<label class="field"><span>Email for e-tickets</span><input name="email" type="email" autocomplete="email" maxlength="254" required></label>' : ''}
      <label class="field"><span>Password</span><input name="password" type="password" maxlength="128" ${register ? 'minlength="6" autocomplete="new-password"' : 'autocomplete="current-password"'} required></label>
      ${formFeedback}
      <button type="submit" class="button button-primary">${register ? 'Create account' : 'Sign in'}</button>
      <div class="auth-toggle">${register ? 'Already registered?' : 'New to FlightTicket?'} <button type="button" data-action="${register ? 'sign-in' : 'register'}" class="button button-link">${register ? 'Sign in' : 'Create an account'}</button></div>
    </form>`);
  dialog.querySelector('[name="username"]').focus();
}

function showAccount() {
  if (!state.profile) return showAuth();
  const profile = state.profile;
  modal('Your account', profile.role === 'ADMIN' ? 'Administrator' : 'Customer', `<div class="modal-body">
    <p><strong>${h(profile.username)}</strong></p>
    ${Number.isSafeInteger(profile.balance) ? `<div class="fare-summary"><span>Available balance</span><strong>${h(money(profile.balance))}</strong></div>` : ''}
    <div class="form-actions"><button data-action="logout" class="button button-outline" type="button">Sign out</button></div>
  </div>`);
}

function syncReturnDate() {
  const fields = searchForm.elements;
  const roundTrip = fields.trip.value === 'round-trip';
  $('#return-field').hidden = !roundTrip;
  fields.returnDate.disabled = !roundTrip;
  fields.returnDate.required = roundTrip;
  fields.returnDate.min = fields.departDate.value || day();
  if (roundTrip && fields.returnDate.value < fields.returnDate.min) fields.returnDate.value = fields.returnDate.min;
}

async function searchFlights() {
  const { trip, returnDate, ...query } = Object.fromEntries(new FormData(searchForm));
  query.passengers = Number(query.passengers);
  if (trip === 'round-trip') query.returnDate = returnDate;
  if (query.origin === query.destination) throw new Error('Choose different departure and destination airports.');
  $('#flight-results').setAttribute('aria-busy', 'true');
  try {
    const results = await request('SEARCH_FLIGHTS', query);
    state.search = query;
    state.results = results;
    state.leg = 'outbound';
    state.outbound = null;
    state.compare.clear();
    renderFlights();
  } finally { $('#flight-results').removeAttribute('aria-busy'); }
}

function flightCard(flight) {
  const prefix = flight.flightNo.slice(0, 2);
  const isAdmin = state.profile?.role === 'ADMIN';
  const action = isAdmin ? 'Update' : state.search.returnDate && state.leg === 'outbound' ? 'Select outbound' : 'Select flight';
  return `<article class="flight-card">
    <div class="airline"><span class="airline-mark" data-airline="${h(prefix)}" aria-hidden="true">${h(prefix)}</span>
      <div><strong>${h(flight.airline)}</strong><small>${h(flight.flightNo)} · ${h(flight.flightId)}</small></div></div>
    <div class="flight-timing">
      <div class="time-block"><strong>${h(clock(flight.departAt))}</strong><small>${h(flight.origin)}</small></div>
      <div class="duration"><small>${h(time(flight.durationMin))}</small><span class="flight-path" aria-hidden="true"></span><small>${flight.status === 'SCHEDULED' ? 'Nonstop' : h(flight.status.toLowerCase())}</small></div>
      <div class="time-block"><strong>${h(clock(flight.arriveAt))}</strong><small>${h(flight.destination)}</small></div>
    </div>
    <div class="price"><strong>${h(money(flight.price))}</strong><small>per traveler · ${h(flight.seatsLeft)} seat${flight.seatsLeft === 1 ? '' : 's'}</small></div>
    <div class="flight-actions"><button class="button button-primary button-sm" type="button" data-action="select-flight" data-flight="${h(flight.flightId)}">${action}</button>
      <label class="compare-check"><input type="checkbox" data-compare="${h(flight.flightId)}" ${state.compare.has(flight.flightId) ? 'checked' : ''} aria-label="Compare ${h(flight.flightNo)}">Compare</label></div>
  </article>`;
}

function renderFlights() {
  const { search, results, leg, outbound, compare } = state;
  if (!results) return;
  $('#leg-controls').hidden = !search.returnDate;
  document.querySelectorAll('.leg-tab').forEach(button => {
    const active = button.dataset.action === leg;
    button.classList.toggle('active', active);
    button.setAttribute('aria-pressed', active);
  });
  $('#leg-status').textContent = outbound ? `Outbound selected · ${outbound.flightNo}` : '';
  let flights = [...(results[leg] ?? [])];
  if (leg === 'inbound' && outbound) flights = flights.filter(flight => new Date(flight.departAt) >= new Date(outbound.arriveAt));
  const sort = $('#sort-flights').value;
  if (sort === 'price') flights.sort((a, b) => a.price - b.price);
  if (sort === 'departure') flights.sort((a, b) => new Date(a.departAt) - new Date(b.departAt));
  if (sort === 'duration') flights.sort((a, b) => a.durationMin - b.durationMin);
  const route = leg === 'outbound' ? `${search.origin} → ${search.destination}` : `${search.destination} → ${search.origin}`;
  $('#results-summary').textContent = `${route} · ${calendar(leg === 'outbound' ? search.departDate : search.returnDate)} · ${flights.length} flight${flights.length === 1 ? '' : 's'}`;
  $('#flight-results').innerHTML = flights.length ? flights.map(flightCard).join('') : empty('No flights found', outbound && leg === 'inbound' ? 'Choose another outbound flight or change your return date.' : 'Try a different date, cabin, or traveler count.');
  $('#compare-button').disabled = compare.size < 2;
  $('#compare-button').textContent = compare.size ? `Compare (${compare.size})` : 'Compare';
}

async function compareFlights() {
  const data = await request('COMPARE_FLIGHTS', { flightIds: [...state.compare], seatClass: state.search.seatClass });
  modal('Compare flights', classes[state.search.seatClass], `<div class="modal-body comparison-wrap"><table class="comparison-table">
    <thead><tr><th>Airline</th><th>Departure</th><th>Arrival</th><th>Time</th><th>Fare per traveler</th></tr></thead>
    <tbody>${data.rows.map(row => `<tr><td><strong>${h(row.airline)}</strong><br><small class="muted">${h(row.flightId)}</small></td>
      <td>${h(clock(row.departAt))}</td><td>${h(clock(row.arriveAt))}</td>
      <td class="${row.flightId === data.fastestFlightId ? 'highlight' : ''}">${h(time(row.durationMin))}</td>
      <td class="${row.flightId === data.cheapestFlightId ? 'highlight' : ''}">${h(money(row.price))}</td></tr>`).join('')}</tbody>
    </table><p class="muted">Lowest fare ${h(data.cheapestFlightId)} · Shortest flight ${h(data.fastestFlightId)}</p></div>`, true);
}

function selectFlight(id) {
  const flight = state.results?.[state.leg]?.find(entry => entry.flightId === id);
  if (!flight) return;
  if (state.profile?.role === 'ADMIN') {
    adminForm.elements.flightId.value = id;
    navigate('admin');
    return;
  }
  if (state.search.returnDate && state.leg === 'outbound') {
    state.outbound = flight;
    state.leg = 'inbound';
    renderFlights();
    return;
  }
  if (state.leg === 'inbound' && (!state.outbound || new Date(flight.departAt) < new Date(state.outbound.arriveAt))) {
    toast('Select an outbound flight before choosing a return.', true);
    return;
  }
  state.bookingDraft = { flights: state.leg === 'inbound' ? [state.outbound, flight] : [flight], ...state.search };
  if (!state.profile) showAuth();
  else showPurchase();
}

function itinerary(flights) {
  return `<div class="itinerary">${flights.map((flight, index) => `<div class="itinerary-leg"><div>
     <strong>${h(flight.origin)} → ${h(flight.destination)}</strong><small>${h(flight.airline)} · ${h(flight.flightNo)}</small></div>
    <div>${h(clock(flight.departAt))}–${h(clock(flight.arriveAt))}<small>${index === 0 ? 'Outbound' : 'Return'} · ${h(calendar(flight.departAt))}</small></div></div>`).join('')}</div>`;
}

function showPurchase() {
  const { flights, passengers, seatClass } = state.bookingDraft;
  const total = passengers * flights.reduce((sum, flight) => sum + flight.price, 0);
  const balance = state.profile.balance;
  const affordable = !Number.isSafeInteger(balance) || balance >= total;
  modal('Confirm your booking', classes[seatClass], `<form class="modal-body" data-form="purchase">
    ${itinerary(flights)}
    ${Array.from({ length: passengers }, (_, i) => `<fieldset class="passenger"><legend>Traveler ${i + 1}</legend>
      <label class="field"><span>Full name</span><input name="fullName${i}" maxlength="100" required></label>
      <div class="field-grid"><label class="field"><span>Date of birth</span><input name="dob${i}" type="date" max="${day()}" required></label>
      <label class="field"><span>Identity number</span><input name="idNumber${i}" maxlength="32" required></label></div></fieldset>`).join('')}
    <div class="fare-summary"><span>Total due</span><strong>${h(money(total))}</strong></div>
    ${Number.isSafeInteger(balance) ? `<p class="${affordable ? 'muted' : 'inline-feedback'}">${affordable ? 'Available balance' : 'Insufficient balance'} · ${h(money(balance))}</p>` : ''}
    ${formFeedback}
    <button type="submit" class="button button-primary" ${affordable ? '' : 'disabled'}>Pay with balance</button>
    </form>`);
}

async function purchase(values) {
  const draft = state.bookingDraft;
  const data = { outboundFlightId: draft.flights[0].flightId, seatClass: draft.seatClass,
    passengers: Array.from({ length: draft.passengers }, (_, i) => ({ fullName: values[`fullName${i}`].trim(), dob: values[`dob${i}`], idNumber: values[`idNumber${i}`].trim() })) };
  if (draft.flights[1]) data.returnFlightId = draft.flights[1].flightId;
  const booking = await request('BOOK_FLIGHT', data);
  state.bookingDraft = null;
  state.outbound = null;
  state.leg = 'outbound';
  for (const leg of booking.legs) {
    const cached = state.results?.[leg.legType === 'OUTBOUND' ? 'outbound' : 'inbound']?.find(flight => flight.flightId === leg.flightId);
    if (cached) cached.seatsLeft = leg.seatsLeft;
  }
  renderFlights();
  modal('Booking confirmed', booking.bookingCode, `<div class="modal-body">
    ${itinerary(booking.legs)}<div class="ticket-code"><span class="muted">E-ticket code</span><strong>${h(booking.eTicketCode)}</strong></div>
    <div class="fare-summary"><span>Paid from balance</span><strong>${h(money(booking.paid))}</strong></div>
    <div class="form-actions"><button type="button" class="button button-outline" data-action="download" data-code="${h(booking.bookingCode)}">Download ticket</button>
    <button type="button" class="button button-primary" data-action="open-bookings">My bookings</button></div></div>`);
}

function statusTag(status) {
  return `<span class="status-tag" data-danger="${status !== 'TICKETED'}">${h(statuses[status] ?? status)}</span>`;
}

async function loadBookings() {
  const list = $('#bookings-list'), user = state.profile?.username;
  const allowed = state.profile?.role === 'USER';
  $('#refresh-bookings').hidden = !allowed;
  if (!allowed) {
    list.innerHTML = state.profile ? empty('Customer bookings', 'Sign in to a customer account to view bookings.') : empty('Sign in to view bookings', 'Your reservations and tickets are saved to your account.', signInButton);
    return;
  }
  list.setAttribute('aria-busy', 'true');
  try {
    const { bookings } = await request('LIST_BOOKINGS');
    if (state.profile?.username !== user) return;
    list.innerHTML = bookings.length ? bookings.map(booking => `<article class="content-card booking-card"><div>
      <h3>${h(booking.bookingCode)}</h3><p class="muted">${h(classes[booking.seatClass])} · ${h(money(booking.totalPaid))}</p></div>
      <div class="booking-card-end">${statusTag(booking.status)}<button class="button button-outline" type="button" data-action="booking" data-code="${h(booking.bookingCode)}">View booking</button></div></article>`).join('') :
      empty('No bookings yet', 'Find a flight and complete checkout to see it here.', '<button class="button button-primary" type="button" data-view="flights">Find flights</button>');
  } catch (error) {
    if (state.profile?.username === user) list.innerHTML = empty('Could not load bookings', error.message);
  } finally { list.removeAttribute('aria-busy'); }
}

async function showBooking(code) {
  const booking = await request('GET_BOOKING', { bookingCode: code });
  state.bookingDetail = booking;
  modal('Booking details', booking.bookingCode, `<div class="modal-body">
    <div>${statusTag(booking.status)}</div>${itinerary(booking.legs)}
    <p><strong>Travelers</strong><br>${booking.passengers.map(person => h(person.fullName)).join(', ')}</p>
    <div class="ticket-code"><span class="muted">E-ticket code</span><strong>${h(booking.eTicketCode)}</strong></div>
    <div class="fare-summary"><span>Total paid</span><strong>${h(money(booking.totalPaid))}</strong></div>
    ${booking.status === 'TICKETED' ? `<div class="form-actions">
      <button type="button" class="button button-link" data-action="cancel-booking">Cancel booking</button>
      <button type="button" class="button button-outline" data-action="change-booking">Change flight</button>
      <button type="button" class="button button-primary" data-action="download" data-code="${h(code)}">Download ticket</button></div>` : ''}
    </div>`);
}

async function downloadTicket(bookingCode) {
  const data = await request('PRINT_TICKET', { bookingCode });
  const file = new Blob([`${data.lines.join('\n')}\n`], { type: 'text/plain;charset=utf-8' });
  const url = URL.createObjectURL(file);
  const a = Object.assign(document.createElement('a'), { href: url, download: /^BK-[a-f0-9]+\.txt$/.test(data.filename) ? data.filename : 'flight-ticket.txt' });
  document.body.append(a);
  a.click();
  a.remove();
  setTimeout(() => URL.revokeObjectURL(url), 1000);
}

function confirmCancellation() {
  const booking = state.bookingDetail;
  modal('Cancel this booking?', booking.bookingCode, `<form class="modal-body" data-form="cancel-booking">
    <p>Cancellation applies to the entire itinerary. If it is eligible, ${h(money(booking.totalPaid))} will be refunded to your balance.</p>
    ${formFeedback}
    <div class="form-actions"><button type="button" class="button button-outline" data-action="booking" data-code="${h(booking.bookingCode)}">Keep booking</button>
    <button type="submit" class="button button-danger">Cancel booking</button></div></form>`);
}

async function cancelBooking() {
  const bookingCode = state.bookingDetail.bookingCode;
  const result = await request('CANCEL_BOOKING', { bookingCode });
  dialog.close();
  void loadBookings();
  toast(`${money(result.refundAmount)} refunded to your balance.`);
}

function showChange() {
  const booking = state.bookingDetail;
  const firstDate = booking.legs[0].departAt.slice(0, 10);
  const earliest = day();
  modal('Change flight', booking.bookingCode, `<form class="modal-body" data-form="change-booking">
    <div class="field-grid">
      <label class="field"><span>Leg to change</span><select name="legType">${booking.legs.map(leg =>
        `<option value="${h(leg.legType)}">${leg.legType === 'OUTBOUND' ? 'Outbound' : 'Return'} · ${h(leg.flightNo)}</option>`).join('')}</select></label>
      <label class="field"><span>New departure date</span><input name="departDate" type="date" min="${earliest}" value="${firstDate >= earliest ? firstDate : earliest}" required></label>
    </div>
    <button type="button" class="button button-outline" data-action="alternatives">Find alternatives</button>
    <label class="field"><span>Replacement flight</span><select name="newFlightId" required disabled><option value="">Find alternatives to choose a flight</option></select></label>
    ${formFeedback}
    <div class="form-actions"><button type="submit" class="button button-primary" disabled>Confirm change</button></div>
  </form>`);
}

function resetAlternatives(form) {
  const select = form.elements.newFlightId;
  select.replaceChildren(new Option('Find alternatives to choose a flight', ''));
  select.disabled = true;
  form.querySelector('[type="submit"]').disabled = true;
}

async function findAlternatives(form) {
  if (!form.elements.departDate.reportValidity()) return;
  const booking = state.bookingDetail;
  const leg = booking.legs.find(flight => flight.legType === form.elements.legType.value);
  const departDate = form.elements.departDate.value;
  const { outbound } = await request('SEARCH_FLIGHTS', { origin: leg.origin, destination: leg.destination,
    departDate, passengers: booking.passengers.length, seatClass: booking.seatClass });
  if (!form.isConnected || form.elements.legType.value !== leg.legType || form.elements.departDate.value !== departDate) return;
  const valid = outbound.filter(flight => {
    if (flight.flightId === leg.flightId) return false;
    if (booking.legs.length === 1) return true;
    return leg.legType === 'OUTBOUND' ? new Date(flight.arriveAt) <= new Date(booking.legs[1].departAt) :
      new Date(flight.departAt) >= new Date(booking.legs[0].arriveAt);
  });
  const select = form.elements.newFlightId;
  select.replaceChildren(new Option(valid.length ? 'Choose a flight' : 'No alternatives for this date', ''), ...valid.map(flight => {
    const difference = (flight.price - leg.price) * booking.passengers.length;
    const fare = difference === 0 ? 'same fare' : difference > 0 ? `+${money(difference)}` : `${money(-difference)} credit`;
    return new Option(`${flight.flightNo} · ${clock(flight.departAt)} · ${fare}`, flight.flightId);
  }));
  select.disabled = !valid.length;
  form.querySelector('[type="submit"]').disabled = true;
}

async function changeBooking(values) {
  const bookingCode = state.bookingDetail.bookingCode;
  const result = await request('CHANGE_BOOKING', { bookingCode, legType: values.legType, newFlightId: values.newFlightId });
  dialog.close();
  void loadBookings();
  const change = result.netAmount > 0 ? ` ${money(result.netAmount)} charged.` : result.netAmount < 0 ? ` ${money(-result.netAmount)} credited.` : '';
  toast(`Flight changed to ${result.newFlight.flightNo}.${change}`);
}

function updateBadge() {
  const badge = $('#notification-count');
  badge.hidden = !state.unread;
  badge.textContent = state.unread > 99 ? '99+' : state.unread;
}

async function loadNotifications() {
  const list = $('#notifications-list'), user = state.profile?.username;
  const allowed = state.profile?.role === 'USER';
  $('#refresh-notifications').hidden = !allowed;
  if (!allowed) {
    list.innerHTML = state.profile ? empty('Customer notifications', 'Flight updates are sent to the customers with affected bookings.') : empty('Sign in to view notifications', 'Flight updates for your bookings will appear here.', signInButton);
    return;
  }
  list.setAttribute('aria-busy', 'true');
  try {
    const { notifications } = await request('GET_NOTIFICATIONS');
    if (state.profile?.username !== user) return;
    list.innerHTML = notifications.length ? [...notifications].reverse().map(event => `<article class="content-card event">
      <span class="event-symbol" aria-hidden="true">✈</span><div><h3>${h(events[event.kind] ?? event.kind)} · ${h(event.flightNo)}</h3>
      <p>${h(event.message)}</p><small class="muted">${h(event.bookingCode)} · ${h(calendar(event.date))} at ${h(clock(event.date))}</small></div></article>`).join('') :
      empty('You’re all caught up', 'Any flight updates for your bookings will appear here.');
    if (state.view === 'notifications') { state.unread = 0; updateBadge(); }
  } catch (error) {
    if (state.profile?.username === user) list.innerHTML = empty('Could not load notifications', error.message);
  } finally { list.removeAttribute('aria-busy'); }
}

function syncAdminFields() {
  const fields = adminForm.elements;
  const delay = fields.action.value === 'DELAY';
  const schedule = fields.action.value === 'RESCHEDULE';
  $('#delay-field').hidden = !delay;
  $('#schedule-fields').hidden = !schedule;
  fields.delayMinutes.required = delay;
  fields.delayMinutes.disabled = !delay;
  for (const name of ['newDepartAt', 'newArriveAt']) {
    fields[name].required = schedule;
    fields[name].disabled = !schedule;
  }
}

function adminPayload(values) {
  const data = { flightId: values.flightId.trim(), action: values.action };
  if (values.reason.trim()) data.reason = values.reason.trim();
  if (values.action === 'DELAY') data.delayMinutes = Number(values.delayMinutes);
  if (values.action === 'RESCHEDULE') {
    const timestamp = value => `${value}${value.length === 16 ? ':00' : ''}+07:00`;
    data.newDepartAt = timestamp(values.newDepartAt);
    data.newArriveAt = timestamp(values.newArriveAt);
  }
  return data;
}

async function applyFlightUpdate(data) {
  const result = await request('ADMIN_UPDATE_FLIGHT', data);
  if (dialog.open) dialog.close();
  $('#admin-result').innerHTML = `<div class="content-card booking-card"><div><h3>${h(result.flight.flightNo)} updated</h3>
    <p class="muted">${h(result.affectedBookings)} affected booking${result.affectedBookings === 1 ? '' : 's'} · ${h(result.flight.status.toLowerCase())}</p></div></div>`;
  state.results = null;
  state.compare.clear();
  $('#flight-results').replaceChildren();
  $('#leg-controls').hidden = true;
  $('#compare-button').disabled = true;
  $('#compare-button').textContent = 'Compare';
  $('#results-summary').textContent = 'Search again to see the updated schedule.';
  toast(`Flight ${result.flight.flightNo} updated.`);
}

async function adminUpdate(values) {
  const data = adminPayload(values);
  if (data.action !== 'CANCEL') return applyFlightUpdate(data);
  state.adminDraft = data;
  modal('Cancel this flight?', data.flightId, `<form class="modal-body" data-form="admin-confirm">
    <p>Customers with affected bookings will be notified and refunded.</p>${formFeedback}
    <div class="form-actions"><button type="button" class="button button-outline" data-action="close">Go back</button>
    <button type="submit" class="button button-danger">Cancel flight</button></div></form>`);
}

async function authenticate(type, values) {
  values.username = values.username.trim();
  if (values.email) values.email = values.email.trim();
  await request(type, values);
  if (state.bookingDraft && state.profile?.role === 'USER') showPurchase();
  else {
    state.bookingDraft = null;
    dialog.close();
    navigate(state.profile?.role === 'ADMIN' ? 'admin' : state.view);
  }
  toast(type === 'REGISTER' ? 'Account created. You’re signed in.' : 'Signed in.');
}

dialog.addEventListener('close', () => { state.bookingDraft = null; state.adminDraft = null; });

document.addEventListener('click', event => {
  const target = event.target.closest('[data-action], [data-view]');
  if (!target) return;
  if (target.dataset.view) { event.preventDefault(); navigate(target.dataset.view); return; }
  const action = target.dataset.action, code = target.dataset.code;
  switch (action) {
    case 'account': showAccount(); break;
    case 'sign-in': showAuth(); break;
    case 'register': showAuth(true); break;
    case 'close': dialog.close(); break;
    case 'logout': void withButton(target, async () => {
      await request('LOGOUT');
      dialog.close();
      navigate('flights');
      toast('Signed out.');
    }); break;
    case 'swap': {
      const { origin, destination } = searchForm.elements;
      [origin.value, destination.value] = [destination.value, origin.value];
      break;
    }
    case 'outbound':
    case 'inbound': state.leg = action; renderFlights(); break;
    case 'compare': void withButton(target, compareFlights); break;
    case 'select-flight': selectFlight(target.dataset.flight); break;
    case 'open-bookings': dialog.close(); navigate('bookings'); break;
    case 'refresh-bookings': void withButton(target, loadBookings); break;
    case 'refresh-notifications': void withButton(target, loadNotifications); break;
    case 'booking': void withButton(target, () => showBooking(code)); break;
    case 'download': void withButton(target, () => downloadTicket(code)); break;
    case 'cancel-booking': confirmCancellation(); break;
    case 'change-booking': showChange(); break;
    case 'alternatives': {
      const form = target.form;
      void withButton(target, () => findAlternatives(form), form.querySelector('.inline-feedback'));
      break;
    }
  }
});

document.addEventListener('change', event => {
  const input = event.target;
  if (input.form === searchForm && ['trip', 'departDate'].includes(input.name)) syncReturnDate();
  if (input.form === adminForm && input.name === 'action') syncAdminFields();
  if (input.id === 'sort-flights') renderFlights();
  if (input.dataset.compare) {
    if (input.checked && state.compare.size >= 5) {
      input.checked = false;
      toast('Select up to five flights to compare.', true);
    } else {
      if (input.checked) state.compare.add(input.dataset.compare);
      else state.compare.delete(input.dataset.compare);
      $('#compare-button').disabled = state.compare.size < 2;
      $('#compare-button').textContent = state.compare.size ? `Compare (${state.compare.size})` : 'Compare';
    }
  }
  const form = input.form;
  if (form?.dataset.form === 'change-booking') {
    if (['legType', 'departDate'].includes(input.name)) resetAlternatives(form);
    else if (input.name === 'newFlightId') form.querySelector('[type="submit"]').disabled = !input.value;
  }
});

const handlers = {
  login: data => authenticate('LOGIN', data),
  register: data => authenticate('REGISTER', data),
  purchase,
  'cancel-booking': cancelBooking,
  'change-booking': changeBooking,
  'admin-confirm': () => applyFlightUpdate(state.adminDraft),
};

document.addEventListener('submit', event => {
  event.preventDefault();
  const form = event.target;
  const work = form === searchForm ? searchFlights : form === adminForm ? adminUpdate : handlers[form.dataset.form];
  if (!work) return;
  const data = Object.fromEntries(new FormData(form));
  void withButton(event.submitter ?? form.querySelector('[type="submit"]'), () => work(data), form.querySelector('.inline-feedback'));
});

async function start() {
  searchForm.elements.departDate.min = day();
  searchForm.elements.departDate.value = day(1);
  syncReturnDate();
  syncAdminFields();
  let session;
  try {
    const response = await fetch('/api/session');
    if (!response.ok) throw new Error('Could not open a browser session.');
    session = await response.json();
    adopt(session);
  } catch (error) {
    showOnline(false);
    feedback($('#search-feedback'), error.message);
    return;
  }
  const stream = new EventSource('/api/events');
  stream.addEventListener('status', event => {
    const previous = state.profile?.username;
    adopt(JSON.parse(event.data));
    if (previous !== state.profile?.username && ['bookings', 'notifications'].includes(state.view)) navigate(state.view);
  });
  stream.addEventListener('notification', event => {
    const detail = JSON.parse(event.data);
    if (state.view !== 'notifications') { state.unread += 1; updateBadge(); }
    else void loadNotifications();
    if (state.view === 'bookings') void loadBookings();
    toast(detail.message);
  });
  stream.onerror = () => showOnline(false);
  if (session.online) void withButton(searchForm.querySelector('[type="submit"]'), searchFlights, $('#search-feedback'));
  else feedback($('#search-feedback'), 'Start the C flight server, then search again.');
}

void start();
