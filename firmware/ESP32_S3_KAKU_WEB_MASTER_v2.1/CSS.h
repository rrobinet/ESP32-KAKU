const char CSS_STYLES[] PROGMEM = R"CSS(
/* SYSTEM BAR */
.systembar {
  background-color: #333;
  text-align: center;
  padding: 5px 0;
}

.systembar a {
  display: inline-block;
  color: white;
  padding: 14px 20px;
  text-decoration: none;
}

.systembar a:hover {
  background-color: #575757;
}

/* Specific overrides inside system bar */
.systembar a.reset-link {
  color: #d32f2f;
  font-weight: bold;
}

.systembar a.logout-link {
  color: #8e44ad;
  font-weight: bold;
}

/* TIME COLORS */
.time-ok {
  color: #2e7d32;
  font-weight: bold;
}

.time-error {
  color: #d32f2f;
  font-weight: bold;
}

/* HEADER + FOOTER SHARED BACKGROUND */
header,
footer {
  background-color: #cce0ff;
  text-align: center;
  padding: 12px;
}

/* HEADER TITLE */
header h1 {
  margin: 0;
  font-size: 20px;
  color: #0000cc;
}

/* FOOTER (element selector) — only if footer has NO class */
footer {
  font-size: 12px;
  color: #666;
  margin-top: 40px;
}

/* FOOTER (class selector) — overrides footer when class="footer" */
footer.footer {
  font-size: 14px;
  color: #0000cc;
  margin-top: 20px;
}



/* --- Global & Base Styles --- */
body {
  background-color: #e6f2ff;
  color: #0000cc;
  font-family: Arial, sans-serif;
  margin: 0;
}

h1 {
  text-align: center;
  background-color: #f0f0f0;
  padding: 12px;
  font-size: 22px;
  color: #0000cc;
  margin: 0 0 20px 0;
}






.backlink {
  text-align: center;
  margin-bottom: 15px;
}

.backlink a {
  font-size: 16px;
  font-weight: bold;
  color: #0000cc;
  text-decoration: none;
}

.backlink a:hover { 
  text-decoration: underline; 
}

/* --- UI Elements (Inputs & Buttons) --- */
input[type="file"],
input[type="time"],
input[type="text"],
input[type="number"],
select {
  color: #0000cc;
  border: 1px solid #0000cc;
  background-color: #f0f8ff;
  padding: 5px;
  font-size: 14px;
}

select option {
  color: #0000cc;
  background-color: #ffffff;
}

input[type="submit"],
button {
  background-color: #0000cc;
  color: white;
  border: none;
  padding: 8px 16px;
  font-size: 14px;
  font-weight: bold;
  border-radius: 4px;
  cursor: pointer;
}

input[type="submit"]:hover,
button:hover {
  background-color: #3333ff;
}

/* --- Option Bar --- */
.optionbar {
  background-color: #f0f0f0;
  text-align: center;
  padding: 10px;
  margin-top: 10px;
}

.optionbar label {
  display: block;
  margin: 8px 0;
  font-weight: bold;
  color: #0000cc;
}

.optionbar input[type="submit"] {
  margin-top: 10px;
  padding: 6px 12px;
}

.optionbar input[type="submit"]:hover {
  background-color: #3333cc;
}

/* --- Tables --- */
table {
  border-collapse: collapse;
  margin: 20px auto;
  border: 2px solid #0000cc;
  width: auto;
  table-layout: auto;
}

th {
  border: 1px solid #0000cc;
  background-color: #f0f0f0;
  color: #0000cc;
  padding: 8px;
  text-align: center;
}

td {
  border: 1px solid #0000cc;
  padding: 6px;
  text-align: center;
}

/* --- Forms & Layouts --- */
form.centered {
  display: flex;
  flex-direction: column;
  align-items: center;
  margin: 20px auto;
}

form.centered label {
  margin: 10px 0;
  font-weight: bold;
}

.centered { 
  text-align: center; 
  margin: 20px 0; 
}

.save-button {
  display: block;
  margin: 20px auto;
  text-align: center;
}
.disable-button {
  opacity: 0.3;
  cursor: not-allowed;
  filter: grayscale(1);
  text-align: center;
  display: inline-block; /* CRITICAL: This keeps it centered in your div */
  padding: 10px 20px;    /* Optional: ensures it looks like the other button */
}

/* --- Status Messages --- */
.success { color: green; font-size: 18px; font-weight: bold; text-align: center; margin-top: 15px; }
.warning { color: orange; font-size: 18px; font-weight: bold; text-align: center; margin-top: 15px; }
.error   { color: red; font-size: 18px; font-weight: bold; text-align: center; margin-top: 15px; }
.info { color: blue; font-size: 18px; font-weight: bold; text-align: center; margin-top: 15px; }

/* --- Config Page Specifics: Centered Compact Columns --- */
.config-layout {
  display: flex;
  justify-content: center;  /* center both columns */
  align-items: flex-start;
  margin: 20px auto;        /* vertical spacing, horizontal auto-centers */
  gap: 20px;                /* space between columns */
  flex-wrap: wrap;           /* stack on small screens */
  max-width: 800px;          /* constrain total width */
}

.config-options,
.config-units {
  flex: none;               /* prevent stretching */
  width: 350px;             /* fixed width */
  margin: 0;
  padding: 10px;
  background-color: #f8fcff; /* subtle background */
  border-radius: 6px;
  box-shadow: 0 2px 4px rgba(0,0,0,0.1);
}

.config-options label {
  display: block;
  margin: 6px 0 2px 0;
  font-weight: bold;
  color: #0000cc;
}

.config-options input,
.config-options select {
  width: 100%;
  padding: 5px;
  margin-bottom: 8px;
  box-sizing: border-box;
}

.config-options .hint {
  font-size: 11px;
  color: #666;
  margin: 0 0 8px 0;
  font-style: italic;
  display: block;
}

.config-units table {
  width: 100%;
  border-collapse: collapse;
}

.config-units th,
.config-units td {
  border: 1px solid #0000cc;
  padding: 4px 6px;  /* tighter spacing */
  text-align: center;
  font-size: 14px;
}

.config-units th {
  background-color: #f0f0f0;
}

.config-units td:first-child {
  width: 40px;  /* smaller unit column */
}

.config-options input,
.config-options select {
  width: 100%;
  padding: 5px;
  margin-bottom: 4px;
  box-sizing: border-box;
  color: #0000cc;   /* ensures blue text/caret */
}
.config-options input[type="password"] {
    border: 1px solid #0000cc;
    border-radius: 4px;
}

///

///

@media (max-width: 750px) {
  .config-options,
  .config-units {
    width: 100%;  /* stack columns on small screens */
  }
}

/* --- WiFi Setup Page --- */
.wifi-form {
  max-width: 400px;
  margin: 40px auto;
  padding: 20px;
  background: #ffffff;
  border-radius: 8px;
  box-shadow: 0 2px 6px rgba(0,0,0,0.2);
}

.wifi-form label {
  display: block;
  margin-bottom: 8px;
  font-weight: bold;
  color: #0000cc;
}

.wifi-form input[type="text"],
.wifi-form input[type="password"] {
  width: 100%;
  padding: 10px;
  margin-bottom: 16px;
}

.wifi-form input[type="submit"] {
  padding: 12px 20px;
  width: 100%;
  font-size: 16px;
}

/* --- Status Grid: 16-card layout --- */
.status-grid {
    display: grid;
    grid-template-columns: repeat(auto-fill, minmax(220px, 1fr));
    gap: 10px;
    justify-content: center;
}

/* --- Unit Card: Force all content to center --- */
.unit-card {
    background: #fff;
    border: 1px solid #ddd;
    border-radius: 10px;
    padding: 15px;
    box-shadow: 0 4px 6px rgba(0,0,0,0.1);
    text-align: center;      /* CRITICAL: Centers all text inside the card */
    display: flex;
    flex-direction: column;
    align-items: center;     /* Centers flex items like the MAC span */
}

.unit-header {
    margin: 0 0 10px 0;
    font-size: 1.1em;
    color: #2c3e50;
    border-bottom: 1px solid #3498db;
    padding-bottom: 5px;
    width: 100%;             /* Ensures the blue line spans the card */
}

/* --- Unit MAC: Adjusted for smaller size and normal weight --- */
.unit-mac {
    font-family: 'Courier New', monospace;
    font-size: 0.9rem;        /* Decreased from 1.05rem to make it smaller */
    font-weight: normal; 
    color: #444;
    padding: 2px 0;          /* Reduced padding since we removed the box look */
    margin: 5px 0;
    display: inline-block;
}
.mac-row {
    font-size: 0.9rem;
    color: #7f8c8d;
    margin: 5px 0;   
}

.state-row {
    font-size: 1rem;
    color: #7f8c8d;
    margin-top: 8px;
}

.state-label { 
    font-size: 1rem;
    font-weight: 700;
    letter-spacing: 0.5px;
    padding: 2px 6px;      /* optional background spacing */
    border-radius: 4px;    /* optional for rounded look */
    transition: all 0.3s ease;
}

.state-on { color: #2ecc71 !important; }
.state-off { color: #e74c3c !important; }
.state-unknown { color: #95a5a6 !important; }
.state-disable { color: #7f8c8d !important; }

.state-dead {
    color: #c0392b !important;
    font-weight: bold;
    font-size: 1.2rem;
}

.unit-card-dead {
    border: 2px dashed #c0392b !important;
    background-color: #fffafa !important; 
    opacity: 0.8;
    filter: grayscale(0.7);
    cursor: not-allowed;
}

/* Container for the form elements */
.reg-container {
  max-width: 300px;
  margin: 0 auto;
  text-align: center;
}

/* Standardized width for inputs */
.reg-input {
  width: 100%;
  max-width: 220px;
  padding: 6px;
  margin-bottom: 10px;
  box-sizing: border-box;
}

.reg-readonly {
  background-color: #eee;
  border: 1px solid #ccc;
  text-align: center;
  color: #555;
}

/* Side-by-side buttons */
.button-row {
  display: flex;
  justify-content: center;
  gap: 10px;
  margin-top: 10px;
}

button:disabled {
  opacity: 0.3;
  cursor: not-allowed;
  filter: grayscale(1);
  text-align: center;
}

////
////
.warn-box {
  padding: 10px;
  margin-bottom: 15px;
  font-size: 0.9em;
}

/* Red error box (WiFi fail, channel mismatch) */
.warn-error {
  border: 2px solid;
  border-radius: 8px;
  border-color: #e74c3c;
  background: #fdf2f2;
  color: #c0392b;
  text-align: center;
}

/* Orange warning box (AP mode) */
.warn-warn {
  border: 2px solid;
  border-radius: 8px;
  border-color: #ff9800;
  background: #fff3cd;
  color: #e67e22;
  text-align: center;
}


)CSS";
