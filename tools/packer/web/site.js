// Inside the HardRPG site (?site) the page gives up its own header and colours.
if (new URLSearchParams(location.search).has('site')) document.documentElement.classList.add('site');

setTimeout(() => {
  const status = document.getElementById('loading');
  if (status && !status.hidden) status.textContent = 'Still loading. If the buttons stay disabled, reload or try a current browser with JavaScript enabled.';
}, 15000);
