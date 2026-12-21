## What's new in 3.0.8

- **Windows: no more short volume drops with "Volume keys → headphones".** If Windows briefly refused to set the headphones' volume (for example while another program opened the device), VSH took the headphones for ones without a volume control and turned the sound down a second time itself, until it opened them again two seconds later. A single refusal is no longer read that way: VSH opens the headphones again at the next check and leaves the sound as it is. Its own volume is only used for headphones that keep refusing for three seconds.
