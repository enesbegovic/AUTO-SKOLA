#include <sodium.h>
#include <mutex>
#include <map>
#include <chrono>
#define CPPHTTPLIB_OPENSSL_SUPPORT
#include<httplib.h>
#include<nlohmann/json.hpp>
#include "Baza.h"
using namespace std;
using json = nlohmann::json;
struct Sesija {
	string UserName;
	string Uloga;
	std::chrono::steady_clock::time_point istice;
};
struct Pokusaji {
	int brojPokusaja = 0;
	std::chrono::steady_clock::time_point Blokadado{};
};
string UlogaIzTokena(const httplib::Request& req, map<string, Sesija>& sesije, mutex& sesijeMutex) {
	string auth = req.get_header_value("Authorization");
	string Prefiks = "Bearer ";
	if (auth.rfind(Prefiks, 0) != 0) {
		return "";
	}
	string token = auth.substr(Prefiks.size());
	std::lock_guard<mutex>lock(sesijeMutex);
	auto it = sesije.find(token);
	if (it == sesije.end()) {
		return "";
	}
	return it->second.Uloga;
}
int main() {
	if (sodium_init() < 0) {
		cout << "Libsodium nije inicijalizovan" << endl;
		return 1;
	}
	Baza baza("AUTO-SKOLA.db");
	std::map<string, Sesija>sesije;
	std::map<string, Pokusaji>pokusaji;
	std::mutex sesijeMutex;
	std::mutex ulogeMutex;
	baza.KreirajTabelu();
	int BrAdmina = baza.BrojAdmina("admin");
	if (BrAdmina == -1) {
		std::cout << "Greska Baze" << std::endl;
		return 1;
	}
	if (BrAdmina == 0) {
		char* lozinka=nullptr;
		size_t velicina = 0;
		_dupenv_s(&lozinka, &velicina, "ADMIN_PASSWORD");
		string lozinkaStr;
		if (lozinka != nullptr) {
			lozinkaStr = lozinka;
			free(lozinka);
		}
		if (lozinkaStr.empty()) {
			std::cout << "Greska:Prazna lozinka" << std::endl;
			return 1;
		}
		char hash[crypto_pwhash_STRBYTES];
		if (crypto_pwhash_str(hash, lozinkaStr.c_str(),lozinkaStr.size(), crypto_pwhash_OPSLIMIT_INTERACTIVE, crypto_pwhash_MEMLIMIT_INTERACTIVE) != 0) {
			std::cout << "Greska pri hashiranju" << std::endl;
			return 1;
		}
		try {
			const string adminIme = "enes";
			baza.DodajKorisnika(adminIme, hash);
			if (!baza.DodajUlogu(adminIme, "admin")) {
				std::cout << "Greska pri postavljanju uloge korisniku" << std::endl;
				return 1;
			}
		}
		catch (const std::exception& e) {
			std::cout << "Greska pri kreiranju admina:" << e.what() << std::endl;
			return 1;
		}
	}
	httplib::SSLServer server("cert.pem","key.pem");
	if (!server.is_valid()) {
		std::cout << "Greska: certifikat ili kljuc nije ucitan" << std::endl;
		return 1;
	}
	server.set_pre_routing_handler([&sesije, &sesijeMutex](const httplib::Request& req, httplib::Response& res) {
		if (req.path == "/" || req.path == "/login") {
			return httplib::Server::HandlerResponse::Unhandled;
		}
		string auth = req.get_header_value("Authorization");
		string Prefiks = "Bearer ";
		if (auth.rfind(Prefiks,0) == 0) {
			string token = auth.substr(Prefiks.size());
			std::lock_guard<mutex>lock(sesijeMutex);
			auto it = sesije.find(token);
			if (it != sesije.end() && it->second.istice > std::chrono::steady_clock::now()) {
				bool DozvoljenoPrijavljenima = (req.method == "GET" && (req.path.rfind("/Automobili", 0) == 0 || req.path.rfind("/Kandidati", 0) == 0 || req.path.rfind("/Polaganja", 0) == 0))
					|| req.path == "/logout";
				if (DozvoljenoPrijavljenima) {
					return httplib::Server::HandlerResponse::Unhandled;
				}
				if (it->second.Uloga == "admin") {
					return httplib::Server::HandlerResponse::Unhandled;
				}
				res.status = 403;
				res.set_content("{\"Greska\":\"Nemate dozvolu za ovu akciju\"}", "application/json");
				return httplib::Server::HandlerResponse::Handled;
			}
		}
		res.status = 401;
		res.set_content("{\"Greska\":\"Nevazeci ili istekao token\"}", "application/json");
		return httplib::Server::HandlerResponse::Handled;
		});
	server.Put("/korisnici/:username/uloga", [&baza, &sesije, &sesijeMutex, &ulogeMutex](const httplib::Request& req, httplib::Response& res) {
		json tijelo = json::parse(req.body, nullptr, false);
		if (tijelo.is_discarded() || !tijelo.is_object() || !tijelo.contains("uloga") || !tijelo["uloga"].is_string()) {
			res.status = 400;
			res.set_content("{\"Greska\":\"Tijelo nije validno\"}", "application/json");
			return;
		}
		string NovaUloga = tijelo["uloga"];
		if (NovaUloga != "admin" && NovaUloga != "korisnik") {
			res.status = 400;
			res.set_content("{\"Greska\":\"Nedozvoljena uloga\"}", "application/json");
			return;
		}
		string auth = req.get_header_value("Authorization");
		string Prefiks = "Bearer ";
		string token = auth.substr(Prefiks.size());
		string Pozivalac;
		{
			std::lock_guard<mutex>lockSesije(sesijeMutex);
			auto it = sesije.find(token);
			if (it == sesije.end()) {
				res.status = 401;
				res.set_content("{\"Greska\":\"Neispravan token\"}", "application/json");
				return;
			}
			Pozivalac = it->second.UserName;
		}
		string meta = req.path_params.at("username");
		std::lock_guard<mutex>lockUloge(ulogeMutex);
		string StaraUloga = baza.UzmiUlogu(meta);
		if (StaraUloga.empty()) {
			res.status = 404;
			res.set_content("{\"Greska\":\"Nepostojeci korisnik\"}", "application/json");
			return;
		}
		if (StaraUloga == NovaUloga) {
			res.status = 200;
			res.set_content("{\"Poruka\":\Uloga je vec postavljena\"}", "application/json");
			return;
		}
		if (StaraUloga == "admin") {
			int BrojAdmina = baza.BrojAdmina("admin");
			if (BrojAdmina < 0) {
				res.status = 500;
				res.set_content("{\"Greska\":\"Greska Baze\"}", "application/json");
				return;
			}
			if (BrojAdmina <= 1 || meta == Pozivalac) {
				res.status = 409;
				res.set_content("{\"Greska\":\"Ne mozete ukloniti zadnjeg admina ili sebe\"}", "application/json");
				return;
			}
		}
		if (!baza.DodajUlogu(meta, NovaUloga)) {
			res.status = 500;
			res.set_content("{\"Greska\":\"Neuspjela promjena uloge\"}", "application/json");
			return;
		}
		{
			std::lock_guard<mutex>lockSesije(sesijeMutex);
			for (auto it = sesije.begin(); it != sesije.end();) {
				if (it->second.UserName == meta) {
					it=sesije.erase(it);
				}
				else {
					++it;
				}
			}
		}
		res.status = 200;
		res.set_content("{\"Poruka\":\"Uloga uspijesno azurirana\"}", "application/json");
		});
	server.Get("/", [](const httplib::Request& req, httplib::Response& res) {
		res.set_content("Server Radi!!!", "text/plain");
		});
	server.Post("/register", [&baza](const httplib::Request& req, httplib::Response& res) {
		try {
			json tijelo = json::parse(req.body);
			string UserName = tijelo.at("username");
			string PassWord = tijelo.at("password");
			char hash[crypto_pwhash_STRBYTES];
			if (crypto_pwhash_str(hash, PassWord.c_str(), PassWord.size(), crypto_pwhash_OPSLIMIT_INTERACTIVE, crypto_pwhash_MEMLIMIT_INTERACTIVE)!=0) {
				res.status = 500;
				res.set_content("{\"Greska\":\"Hashiranje nije uspijelo\"}", "application/json");
				return;
			}
			baza.DodajKorisnika(UserName, hash);
			json Poruka;
			Poruka["Poruka"] = "Korisnik uspijesno dodan";
			res.status = 201;
			res.set_content(Poruka.dump(4), "application/json");
		}
		catch (const std::exception& e) {
			json Greska;
			Greska["Greska"] = e.what();
			res.status = 400;
			res.set_content(Greska.dump(4), "application/json");
		}
		});
	server.Post("/login", [&baza, &sesije, &sesijeMutex, &pokusaji](const httplib::Request& req, httplib::Response& res) {
		try {
			json tijelo = json::parse(req.body);
			string UserName = tijelo.at("username");
			string PassWord = tijelo.at("password");
			auto sada = std::chrono::steady_clock::now();
			{
				std::lock_guard<mutex>lock(sesijeMutex);
				auto it = pokusaji.find(UserName);
				if (it != pokusaji.end() && it->second.brojPokusaja >= 5) {
					if (it->second.Blokadado > sada) {
						auto ostatak = std::chrono::duration_cast<std::chrono::seconds>(it->second.Blokadado - sada).count();
						res.status = 429;
						res.set_header("Retry-After", std::to_string(ostatak));
						res.set_content("{\"Greska\":\"Previse neuspjelih pokusaja, pokusajte kasnije\"}", "application/json");
						return;
					}
					pokusaji.erase(it);
				}
			}
			string Hash = baza.UzmiHash(UserName);
			if (Hash.empty() || crypto_pwhash_str_verify(Hash.c_str(), PassWord.c_str(), PassWord.size()) != 0) {
				{
					std::lock_guard<mutex>lock(sesijeMutex);
					auto& p = pokusaji[UserName];
					p.brojPokusaja++;
					if (p.brojPokusaja >= 5) {
						p.Blokadado = sada + std::chrono::minutes(15);
					}
				}
				res.status = 401;
				res.set_content("{\"Greska\":\"Pogresno korisnicko ime ili lozinka\"}", "application/json");
				return;
			}
			unsigned char bajtovi[32];
			randombytes_buf(bajtovi, sizeof bajtovi);
			char token[sodium_base64_ENCODED_LEN(sizeof bajtovi, sodium_base64_VARIANT_URLSAFE_NO_PADDING)];
			sodium_bin2base64(token, sizeof token, bajtovi, sizeof bajtovi, sodium_base64_VARIANT_URLSAFE_NO_PADDING);
			string Uloga = baza.UzmiUlogu(UserName);
			{
				std::lock_guard<mutex>lock(sesijeMutex);
				pokusaji.erase(UserName);
				for (auto it = sesije.begin(); it != sesije.end();) {
					if (it->second.istice < std::chrono::steady_clock::now()) {
						it = sesije.erase(it);
					}
					else {
						++it;
					}
				}
				sesije[token] = { UserName,Uloga,std::chrono::steady_clock::now() + std::chrono::hours(1) };
			}
			json Poruka;
			Poruka["Token"] = token;
			res.status = 200;
			res.set_content(Poruka.dump(4), "application/json");
		}
		catch (const std::exception& e) {
			json Greska;
			Greska["Greska"] = e.what();
			res.status = 400;
			res.set_content(Greska.dump(4), "application/json");
		}
		});
	server.Post("/logout", [&sesije, &sesijeMutex](const httplib::Request& req, httplib::Response& res) {
		string auth = req.get_header_value("Authorization");
		string Prefiks = "Bearer ";
		string token = auth.substr(Prefiks.size());
		{
			std::lock_guard<mutex>lock(sesijeMutex);
			sesije.erase(token);
		}
		res.status = 200;
		res.set_content("{\"Poruka\":\"Odjava uspijesna\"}", "application/json");
		});
	server.Get("/Automobili", [&baza](const httplib::Request& req, httplib::Response& res) {
		std::vector<Automobil>automobili = baza.UzmiSveAutomobile();
		json rezultat = json::array();
		for (const auto& a : automobili) {
			json ja;
			ja["ID"] = a.ID;
			ja["Marka Automobila"] = a.Marka;
			ja["Registarska Oznaka"] = a.Registracija;
			rezultat.push_back(ja);
		}
		res.set_content(rezultat.dump(4), "application/json");
		});
	server.Post("/Automobili", [&baza](const httplib::Request& req, httplib::Response& res) {
		try {
			json tijelo = json::parse(req.body);
			string Marka = tijelo.at("marka");
			string Registracija = tijelo.at("registracija");
			baza.DodajAutomobil(Marka, Registracija);
			json Poruka;
			Poruka["Poruka"] = "Automobil uspijesno dodan";
			res.status = 201;
			res.set_content(Poruka.dump(4), "application/json");
		}
		catch (const std::exception& e) {
			json Greska;
			Greska["Greska"] = e.what();
			res.status = 400;
			res.set_content(Greska.dump(4), "application/json");
		}
		});
	server.Delete("/Automobili/:RegistarskaOznaka", [&baza](const httplib::Request& req, httplib::Response& res) {
		try {
			string Registracija = req.path_params.at("RegistarskaOznaka");
			baza.UkloniAutomobil(Registracija);
			json Poruka;
			Poruka["Poruka"] = "Automobil uspjesno uklonjen";
			res.status = 200;
			res.set_content(Poruka.dump(4), "application/json");
		}
		catch (const std::exception& e) {
			json Greska;
			Greska["Greska"] = e.what();
			res.status = 400;
			res.set_content(Greska.dump(4), "application/json");
		}
		});
	server.Get("/Instruktori", [&baza,&sesije,&sesijeMutex](const httplib::Request& req, httplib::Response& res) {
		std::vector<Instruktor>instruktori = baza.UzmiSveInstruktore();
		bool jeAdmin = (UlogaIzTokena(req,sesije,sesijeMutex) == "admin");
		json rezultat = json::array();
		for (const auto& i : instruktori) {
			json ji;
			ji["ID"] = i.ID;
			ji["Ime i Prezime"] = i.ImePrezime;
			if (jeAdmin) {
				ji["JMBG"] = i.JMBG;
			}
			rezultat.push_back(ji);
		}
		res.set_content(rezultat.dump(4), "application/json");
		});
	server.Post("/Instruktori", [&baza](const httplib::Request& req, httplib::Response& res) {
		try {
			json tijelo = json::parse(req.body);
			string ImePrezime = tijelo.at("imeprezime");
			string JMBG = tijelo.at("JMBG");
			baza.DodajInstruktora(ImePrezime, JMBG);
			json Poruka;
			Poruka["Poruka"] = "Instruktor uspijesno dodan";
			res.status = 201;
			res.set_content(Poruka.dump(4), "application/json");
		}
		catch (const std::exception& e) {
			json Greska;
			Greska["Greska"] = e.what();
			res.status = 400;
			res.set_content(Greska.dump(4), "application/json");
		}
		});
	server.Delete("/Instruktori/:JMBG", [&baza](const httplib::Request& req, httplib::Response& res) {
		try {
			string JMBG = req.path_params.at("JMBG");
			baza.UkloniInstruktora(JMBG);
			json Poruka;
			Poruka["Poruka"] = "Instruktor uspijesno uklonjen";
			res.status = 200;
			res.set_content(Poruka.dump(4), "application/json");
		}
		catch (const std::exception& e) {
			json Greska;
			Greska["Greska"] = e.what();
			res.status = 400;
			res.set_content(Greska.dump(4), "application/json");
		}
		});
	server.Get("/Kandidati", [&baza](const httplib::Request& req, httplib::Response& res) {
		std::vector<Kandidat>kandidati = baza.UzmiSveKandidate();
		json rezultat = json::array();
		for (const auto& k : kandidati) {
			json jk;
			jk["ID"] = k.ID;
			jk["Ime i Prezime"] = k.ImePrezime;
			jk["Datum Rodjenja"] = k.DatumRodjenja;
			rezultat.push_back(jk);
		}
		res.set_content(rezultat.dump(4), "application/json");
		});
	server.Post("/Kandidati", [&baza](const httplib::Request& req, httplib::Response& res) {
		try {
			json tijelo = json::parse(req.body);
			string ImePrezime = tijelo.at("imeprezime");
			string datumRodjenja = tijelo.at("datumrodjenja");
			string JMBG = tijelo.at("JMBG");
			baza.DodajKandidata(ImePrezime, datumRodjenja, JMBG);
			json Poruka;
			Poruka["Poruka"] = "Kandidat je uspijesno dodan";
			res.status = 201;
			res.set_content(Poruka.dump(4), "application/json");
		}
		catch (const std::exception& e) {
			json Greska;
			Greska["Greska"] = e.what();
			res.status = 400;
			res.set_content(Greska.dump(4), "application/json");
		}
		});
	server.Delete("/Kandidati/:JMBG", [&baza](const httplib::Request& req, httplib::Response& res) {
		try {
			string JMBG = req.path_params.at("JMBG");
			baza.UkloniKandidata(JMBG);
			json Poruka;
			Poruka["Poruka"] = "Kandidat uspijesno uklonjen";
			res.status = 200;
			res.set_content(Poruka.dump(4), "application/json");
		}
		catch (const std::exception& e) {
			json Greska;
			Greska["Greska"] = e.what();
			res.status = 400;
			res.set_content(Greska.dump(4), "application/json");
		}
		});
	server.Get("/Polaganja", [&baza](const httplib::Request& req, httplib::Response& res) {
		std::vector<Polaganje>polaganja = baza.UzmiSvaPolaganja();
		json rezultat = json::array();
		for (const auto& p : polaganja) {
			json jp;
			jp["ID"] = p.ID;
			jp["Ime i Prezime Kandidata"] = p.ImePrezimeKandidata;
			jp["Ime i Prezime Instruktora"] = p.ImePrezimeInstruktora;
			jp["Automobil Na Kojem Kandidat Polaze"] = p.MarkaAutomobila;
			jp["Registarska Oznaka Automobila"] = p.RegistarskaOznaka;
			jp["Kategorija Koju Kandidat Polaze"] = p.Kategorija;
			jp["Datum Polaganja"] = p.DatumPolaganja;
			jp["Rezultat Polaganja"] = p.Polozio;
			rezultat.push_back(jp);
		}
		res.set_content(rezultat.dump(4), "application/json");
		});
	server.Post("/Polaganja", [&baza](const httplib::Request& req, httplib::Response& res) {
		try {
			json tijelo = json::parse(req.body);
			string JMBGKandidata = tijelo.at("JMBGKandidata");
			string JMBGInstruktora = tijelo.at("JMBGInstruktora");
			string RegistarskaOznaka = tijelo.at("Registracija");
			string Kategorija = tijelo.at("Kategorija");
			string DatumPolaganja = tijelo.at("DatumPolaganja");
			int PolaganjeID=baza.ZakaziPolaganje(JMBGKandidata, JMBGInstruktora, RegistarskaOznaka, Kategorija, DatumPolaganja);
			json Poruka;
			Poruka["Poruka"] = "Polaganje uspijesno zakazano";
			res.status = 201;
			res.set_content(Poruka.dump(4), "application/json");
		}
		catch(const std::exception&e){
			json Greska;
			Greska["Greska"] = e.what();
			res.status = 400;
			res.set_content(Greska.dump(4), "application/json");
		}
		});
	server.Post("/Polaganja/Rezultati", [&baza](const httplib::Request& req, httplib::Response& res) {
		try {
			json tijelo = json::parse(req.body);
			vector<pair<int, int>>rezultati;
			for (const auto& r : tijelo.at("rezultati")) {
				int PolaganjeID = r.at("polaganjeid");
				int Polozio = r.at("polozio");
				rezultati.push_back({ PolaganjeID,Polozio });
			}
			baza.UnesiRezultatePolaganja1(rezultati);
			json Poruka;
			Poruka["Poruka"] = "Uspijesni azurirani rezultati";
			res.status = 200;
			res.set_content(Poruka.dump(4), "application/json");
		}
		catch(const std::exception&e){
			json Greska;
			Greska["Greska"] = e.what();
			res.status = 400;
			res.set_content(Greska.dump(4), "application/json");
		}
		});
	server.Get("/Polaganja/Aktivna", [&baza](const httplib::Request& req, httplib::Response& res) {
		std::vector<Polaganje>polaganja = baza.UzmiSvaAktivnaPolaganja();
		json rezultat = json::array();
		for (const auto& p : polaganja) {
			json jp;
			jp["ID"] = p.ID;
			jp["Ime i Prezime Kandidata"] = p.ImePrezimeKandidata;
			jp["Ime i Prezime Instruktora"] = p.ImePrezimeInstruktora;
			jp["Automobil Na Kojem Kandidat Polaze"] = p.MarkaAutomobila;
			jp["Registarska Oznaka Automobila"] = p.RegistarskaOznaka;
			jp["Kategorija Koju Kandidat Polaze"] = p.Kategorija;
			jp["Datum Polaganja"] = p.DatumPolaganja;
			jp["Rezultat Polaganja"] = p.Polozio;
			rezultat.push_back(jp);
		}
		res.set_content(rezultat.dump(4), "application/json");
		
		});
	server.Get("/Polaganja/Zavrsena", [&baza](const httplib::Request& req, httplib::Response& res) {
		std::vector<Polaganje>polaganja = baza.UzmiSvaZavrsenaPolaganja();
		json rezultat = json::array();
		for (const auto& p : polaganja) {
			json jp;
			jp["ID"] = p.ID;
			jp["Ime i Prezime Kandidata"] = p.ImePrezimeKandidata;
			jp["Ime i Prezime Instruktora"] = p.ImePrezimeInstruktora;
			jp["Automobil Na Kojem Kandidat Polaze"] = p.MarkaAutomobila;
			jp["Registarska Oznaka Automobila"] = p.RegistarskaOznaka;
			jp["Kategorija Koju Kandidat Polaze"] = p.Kategorija;
			jp["Datum Polaganja"] = p.DatumPolaganja;
			jp["Rezultat Polaganja"] = p.Polozio;
			rezultat.push_back(jp);
		}
		res.set_content(rezultat.dump(4), "application/json");
		});
	server.Get("/Kandidati/Najmladji", [&baza](const httplib::Request& req, httplib::Response& res) {
		Kandidat k = baza.UzmiNajmladjegKandidata();
		json rezultat;
		rezultat["ID"] = k.ID;
		rezultat["Ime i Prezime"] = k.ImePrezime;
		rezultat["Datum Rodjenja"] = k.DatumRodjenja;
		res.set_content(rezultat.dump(4), "application/json");
		});
	server.Get("/Kandidati/Status", [&baza](const httplib::Request& req, httplib::Response& res) {
		vector<StatusKandidata>statusi = baza.UzmiSveStatuseKandidata();
		json rezultat = json::array();
		for (const auto& s : statusi) {
			json js;
			js["ID"] = s.ID;
			js["Ime i Prezime"] = s.ImePrezime;
			js["Datum Rodjenja"] = s.DatumRodjenja;
			js["Status Polaganja"] = s.Status;
			rezultat.push_back(js);
		}
		res.set_content(rezultat.dump(4), "application/json");
		});
	server.Get("/Instruktori/BrojPolaganja", [&baza,&sesije,&sesijeMutex](const httplib::Request& req, httplib::Response& res) {
		std::vector<PolaganjaInstruktora>brpolagnja = baza.UzmiBrojPolaganjaZaSveInstruktore();
		bool jeAdmin = (UlogaIzTokena(req,sesije,sesijeMutex) == "admin");
		json rezultat = json::array();
		for (const auto& bp : brpolagnja) {
			json jbp;
			jbp["ID"] = bp.ID;
			jbp["Ime i Prezime"] = bp.ImePrezime;
			if (jeAdmin) {
				jbp["JMBG"] = bp.JMBG;
			}
			jbp["Broj Polaganja"] = bp.BrojPolaganja;
			rezultat.push_back(jbp);
		}
		res.set_content(rezultat.dump(4), "application/json");
		});
	server.Get("/Instruktori/ZauzetiInstruktori", [&baza,&sesije,&sesijeMutex](const httplib::Request& req, httplib::Response& res) {
		std::vector<PolaganjaInstruktora> polaganja = baza.UzmiSveInstruktoreKojiImajuViseOdJednogAktivnogPolaganja();
		bool jeAdmin = (UlogaIzTokena(req,sesije,sesijeMutex) == "admin");
		json rezultat = json::array();
		for (const auto& x : polaganja) {
			json jpi;
			jpi["ID"] = x.ID;
			jpi["Ime i Prezime"] = x.ImePrezime;
			if (jeAdmin) {
				jpi["JMBG"] = x.JMBG;
			}
			jpi["Broj Polaganja"] = x.BrojPolaganja;
			rezultat.push_back(jpi);
		}
		res.set_content(rezultat.dump(4), "application/json");
		});
	std::cout << "Server Pokrenut Na https://localhost:8080" << std::endl;
	server.listen("0.0.0.0", 8080);
	return 0;
}