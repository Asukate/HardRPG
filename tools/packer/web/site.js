// Inside the HardRPG site (?site) the page gives up its own header and colours.
if (new URLSearchParams(location.search).has('site')) document.documentElement.classList.add('site');
