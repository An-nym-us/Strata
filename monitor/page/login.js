// Sends the login form as JSON and opens the page when the hub says yes; says in a few words when it does not.
const form = document.getElementById('login-form')
const said = document.getElementById('login-said')

form.addEventListener('submit', async (event) => {
  event.preventDefault()
  said.textContent = ''
  const body = JSON.stringify({ login: form.login.value, password: form.password.value })
  try {
    const response = await fetch('/login', { method: 'POST', headers: { 'Content-Type': 'application/json' }, body, cache: 'no-store' })
    if (response.status === 204) {
      window.location.assign('/')
      return
    }
    said.textContent = response.status === 429 ? 'Too many tries. Wait a minute and try again.' : 'Wrong login or password.'
  } catch {
    said.textContent = 'The monitor cannot be reached.'
  }
})
