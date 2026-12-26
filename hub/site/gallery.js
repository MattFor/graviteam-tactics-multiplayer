// Adds buttons and a counter to each strip of pictures. Without this script the strip still scrolls.
for (const gallery of document.querySelectorAll(".gallery")) {
	const strip = gallery.querySelector(".strip");
	const total = strip.children.length;
	const place = document.createElement("span");
	const bar = document.createElement("div");
	bar.className = "turn";
	let at = 0;
	let rest = 0;

	const show = () => {
		place.textContent = `${at + 1} of ${total}`;
	};
	const button = (sign, words, step) => {
		const made = document.createElement("button");
		made.type = "button";
		made.textContent = sign;
		made.setAttribute("aria-label", `${words}: ${strip.getAttribute("aria-label")}`);
		made.addEventListener("click", () => {
			at = (at + step + total) % total;
			strip.scrollTo({ left: at * strip.clientWidth });
			show();
		});
		return made;
	};

	// a swipe or a key also moves the strip; the counter follows when it stands still
	strip.addEventListener("scroll", () => {
		clearTimeout(rest);
		rest = setTimeout(() => {
			at = Math.round(strip.scrollLeft / strip.clientWidth);
			show();
		}, 100);
	});
	bar.append(button("\u2039", "Previous picture", -1), place, button("\u203a", "Next picture", 1));
	gallery.append(bar);
	show();
}
